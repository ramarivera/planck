/*
 * Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
 * Portions adapted from anomalyco/blood pkg/quic/quic_shim.c,
 * Copyright (c) 2026 Anomaly, licensed under the MIT License.
 */

/* -------------------------------------------------------------------------- */
/* Connection metadata, peer cert inspection, TLS 1.3 EKM export              */
/* -------------------------------------------------------------------------- */

void planck_quic_conn_status(void *ptr, pq_conn_status *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn) return;

    out->handshake_completed = ngtcp2_conn_get_handshake_completed2(c->conn) ? 1u : 0u;
    out->handshake_confirmed = (c->handshake_confirmed != 0u) ? 1u : 0u;
    out->closing = ngtcp2_conn_in_closing_period2(c->conn) ? 1u : 0u;
    out->draining = ngtcp2_conn_in_draining_period2(c->conn) ? 1u : 0u;
    out->closed = (out->closing || out->draining || c->closed_event_emitted) ? 1u : 0u;
    out->streams_bidi_left = ngtcp2_conn_get_streams_bidi_left2(c->conn);
    out->streams_uni_left = ngtcp2_conn_get_streams_uni_left2(c->conn);
    out->max_data_left = ngtcp2_conn_get_max_data_left2(c->conn);

    const ngtcp2_ccerr *cc = ngtcp2_conn_get_ccerr2(c->conn);
    if (cc && (out->closing || out->draining || cc->error_code != 0 || cc->reasonlen > 0)) {
        out->has_close_err = 1u;
        out->close_is_app = (cc->type == NGTCP2_CCERR_TYPE_APPLICATION) ? 1u : 0u;
        out->close_code = cc->error_code;
        out->close_frame_type = cc->frame_type;
    }
}

int32_t planck_quic_conn_alpn(void *ptr, uint8_t *out, size_t out_cap) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->ssl) return 0;
    const unsigned char *alpn = NULL;
    unsigned int alpn_len = 0;
    SSL_get0_alpn_selected(c->ssl, &alpn, &alpn_len);
    if (!alpn || alpn_len == 0) return 0;
    if (alpn_len > out_cap) return PQ_ERR_BUF_TOO_SMALL;
    if (out) memcpy(out, alpn, alpn_len);
    return (int32_t)alpn_len;
}

size_t planck_quic_conn_close_reason(void *ptr, uint8_t *out, size_t out_cap) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || !out || out_cap == 0) return 0;
    const ngtcp2_ccerr *cc = ngtcp2_conn_get_ccerr2(c->conn);
    if (!cc || !cc->reason || cc->reasonlen == 0) return 0;
    size_t n = cc->reasonlen;
    if (n > out_cap) n = out_cap;
    memcpy(out, cc->reason, n);
    return n;
}

void planck_quic_conn_stats(void *ptr, pq_conn_stats *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn) return;
    ngtcp2_conn_info ci;
    memset(&ci, 0, sizeof(ci));
    ngtcp2_conn_get_conn_info2(c->conn, &ci);
    out->latest_rtt_ns = ci.latest_rtt;
    out->min_rtt_ns = ci.min_rtt;
    out->smoothed_rtt_ns = ci.smoothed_rtt;
    out->rttvar_ns = ci.rttvar;
    out->cwnd = ci.cwnd;
    out->bytes_in_flight = ci.bytes_in_flight;
    out->pkt_sent = ci.pkt_sent;
    out->bytes_sent = ci.bytes_sent;
    out->pkt_recv = ci.pkt_recv;
    out->bytes_recv = ci.bytes_recv;
    out->pkt_lost = ci.pkt_lost;
    out->bytes_lost = ci.bytes_lost;
}

int32_t planck_quic_conn_remote_params(void *ptr, pq_remote_params *out) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || !out) return PQ_ERR_INVALID_ARG;
    const ngtcp2_transport_params *rp = ngtcp2_conn_get_remote_transport_params2(c->conn);
    if (!rp) return PQ_ERR_INVALID_STATE;
    out->max_idle_timeout_ns = rp->max_idle_timeout;
    out->initial_max_data = rp->initial_max_data;
    out->initial_max_stream_data_bidi_local = rp->initial_max_stream_data_bidi_local;
    out->initial_max_stream_data_bidi_remote = rp->initial_max_stream_data_bidi_remote;
    out->initial_max_stream_data_uni = rp->initial_max_stream_data_uni;
    out->initial_max_streams_bidi = rp->initial_max_streams_bidi;
    out->initial_max_streams_uni = rp->initial_max_streams_uni;
    out->max_udp_payload_size = rp->max_udp_payload_size;
    out->active_connection_id_limit = rp->active_connection_id_limit;
    return PQ_OK;
}

int32_t planck_quic_conn_remote_addr(void *ptr, pq_addr *out) {
    if (!out) return PQ_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn) return PQ_ERR_INVALID_ARG;
    pq_copy_path_remote(ngtcp2_conn_get_path2(c->conn), out);
    return out->family != 0 ? PQ_OK : PQ_ERR_INVALID_STATE;
}

int32_t planck_quic_conn_peer_cert_fp(void *ptr, uint8_t *fp32_out) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->ssl || !fp32_out) return PQ_ERR_INVALID_ARG;
    if (c->has_peer_fp) {
        memcpy(fp32_out, c->peer_fp, 32u);
        return PQ_OK;
    }
    X509 *peer = SSL_get1_peer_certificate(c->ssl);
    if (!peer) return PQ_ERR_NO_PEER_CERT;
    unsigned int fp_len = 0;
    int ok = (X509_digest(peer, EVP_sha256(), c->peer_fp, &fp_len) == 1 && fp_len == 32u);
    X509_free(peer);
    if (!ok) return PQ_ERR_TLS;
    c->has_peer_fp = 1;
    memcpy(fp32_out, c->peer_fp, 32u);
    return PQ_OK;
}

int32_t planck_quic_conn_peer_cert_der(
    void *ptr,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len
) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->ssl || !out_len) return PQ_ERR_INVALID_ARG;
    *out_len = 0;
    X509 *peer = SSL_get1_peer_certificate(c->ssl);
    if (!peer) return PQ_ERR_NO_PEER_CERT;
    int der_n = i2d_X509(peer, NULL);
    if (der_n <= 0) {
        X509_free(peer);
        return PQ_ERR_INTERNAL;
    }
    *out_len = (size_t)der_n;
    if ((size_t)der_n > out_cap) {
        X509_free(peer);
        return PQ_ERR_BUF_TOO_SMALL;
    }
    if (out) {
        unsigned char *p = out;
        if (i2d_X509(peer, &p) != der_n) {
            X509_free(peer);
            return PQ_ERR_INTERNAL;
        }
    }
    X509_free(peer);
    return PQ_OK;
}

int32_t planck_quic_conn_export_keying_material(
    void *ptr,
    const uint8_t *label,
    size_t label_len,
    const uint8_t *context,
    size_t context_len,
    uint32_t use_context,
    uint8_t *out,
    size_t out_len
) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->ssl || !c->conn || !label || label_len == 0 ||
        (context_len > 0 && !context) || !out || out_len == 0) {
        return PQ_ERR_INVALID_ARG;
    }
    if (!c->handshake_completed && !ngtcp2_conn_get_handshake_completed2(c->conn)) {
        return PQ_ERR_INVALID_STATE;
    }
    const unsigned char *ctx_ptr = (use_context && context_len > 0) ? context : NULL;
    size_t ctx_len = use_context ? context_len : 0u;
    int rv = SSL_export_keying_material(
        c->ssl,
        out,
        out_len,
        (const char *)label,
        label_len,
        ctx_ptr,
        ctx_len,
        use_context ? 1 : 0
    );
    if (rv != 1) {
        ERR_clear_error();
        return PQ_ERR_TLS;
    }
    return PQ_OK;
}

size_t planck_quic_conn_scids(void *ptr, uint8_t *out, size_t max_cids, uint8_t *lens_out) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || !out || !lens_out || max_cids == 0) return 0;
    size_t n = ngtcp2_conn_get_scid(c->conn, NULL);
    if (n == 0 || n > SIZE_MAX / sizeof(ngtcp2_cid)) return 0;
    ngtcp2_cid stack_cids[16];
    ngtcp2_cid *cids = n <= 16u ? stack_cids : (ngtcp2_cid *)malloc(n * sizeof(ngtcp2_cid));
    if (!cids) return 0;
    size_t got = ngtcp2_conn_get_scid(c->conn, cids);
    if (got > n) got = n;
    if (got > max_cids) got = max_cids;
    for (size_t i = 0; i < got; i++) {
        size_t len = cids[i].datalen;
        if (len > NGTCP2_MAX_CIDLEN) len = NGTCP2_MAX_CIDLEN;
        lens_out[i] = (uint8_t)len;
        memcpy(out + i * NGTCP2_MAX_CIDLEN, cids[i].data, len);
    }
    if (cids != stack_cids) free(cids);
    return got;
}

/* -------------------------------------------------------------------------- */
/* Streams                                                                    */
/* -------------------------------------------------------------------------- */

int32_t planck_quic_stream_open(void *ptr, uint32_t is_uni, int64_t *stream_id_out) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || !stream_id_out) return PQ_ERR_INVALID_ARG;
    int64_t sid = -1;
    int rv = is_uni
        ? ngtcp2_conn_open_uni_stream(c->conn, &sid, NULL)
        : ngtcp2_conn_open_bidi_stream(c->conn, &sid, NULL);
    if (rv != 0) return pq_map_ngtcp2_err(rv);
    pq_stream *s = pq_stream_get_or_create(c, sid, NULL);
    if (!s) return PQ_ERR_NOMEM;
    *stream_id_out = sid;
    return PQ_OK;
}

int32_t planck_quic_stream_write(
    void *ptr,
    int64_t stream_id,
    const uint8_t *data,
    size_t len,
    uint32_t fin,
    size_t *written_out
) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || !written_out || stream_id < 0 || (len > 0 && !data)) return PQ_ERR_INVALID_ARG;
    *written_out = 0;

    pq_stream *s = pq_stream_find(c, stream_id);
    if (!s) return PQ_ERR_STREAM_NOT_FOUND;
    if (((s->id & 2) != 0 && (uint32_t)(s->id & 1) != c->is_server) ||
        s->tx_closed || s->tx_fin_queued || s->peer_stop_sending) {
        return PQ_ERR_STREAM_STATE;
    }

    size_t avail_cap = (s->tx_unacked < c->max_stream_tx_buf)
        ? (c->max_stream_tx_buf - s->tx_unacked)
        : 0u;
    size_t to_write = len;
    if (to_write > avail_cap) {
        to_write = avail_cap;
        s->tx_write_stalled = 1;
    }

    size_t off = 0;
    while (off < to_write) {
        if (!s->tx_tail || s->tx_tail->len == s->tx_tail->cap) {
            size_t rem = to_write - off;
            size_t hint = s->tx_tail ? (s->tx_tail->cap >= PQ_CHUNK_MED ? PQ_CHUNK_LARGE : PQ_CHUNK_MED) : rem;
            if (rem > hint) hint = rem;
            pq_chunk *ch = pq_chunk_alloc(c, hint);
            if (!ch) return PQ_ERR_NOMEM;
            pq_chunk *prev_tail = s->tx_tail;
            if (prev_tail) {
                prev_tail->next = ch;
            } else {
                s->tx_head = ch;
            }
            s->tx_tail = ch;
            if (!s->tx_send_chunk || (s->tx_send_chunk == prev_tail && s->tx_send_pos == prev_tail->len)) {
                s->tx_send_chunk = ch;
                s->tx_send_pos = 0;
            }
        }
        size_t space = s->tx_tail->cap - s->tx_tail->len;
        size_t take = to_write - off;
        if (take > space) take = space;
        memcpy(s->tx_tail->data + s->tx_tail->len, data + off, take);
        s->tx_tail->len += (uint32_t)take;
        s->tx_unacked += take;
        s->tx_unsent += take;
        off += take;
    }

    if (fin && off == len) {
        s->tx_fin_queued = 1;
    }
    pq_writable_add(c, s);
    *written_out = off;
    return PQ_OK;
}

int32_t planck_quic_stream_readable(
    void *ptr,
    int64_t stream_id,
    size_t *avail_out,
    uint32_t *fin_out
) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || !avail_out || !fin_out || stream_id < 0) return PQ_ERR_INVALID_ARG;
    *avail_out = 0;
    *fin_out = 0;
    pq_stream *s = pq_stream_find(c, stream_id);
    if (!s) return PQ_ERR_STREAM_NOT_FOUND;
    *avail_out = s->rx_bytes;
    if (s->rx_bytes == 0) {
        s->readable_notified = 0;
        *fin_out = s->rx_fin ? 1u : 0u;
        if (s->rx_fin) s->rx_fin_delivered = 1;
        if (s->closed && s->rx_fin) {
            if (!s->peer_reset && !s->peer_stop_sending) {
                pq_stream_unlink_and_free(c, s);
            } else {
                pq_tomb_push_or_evict(c, s);
            }
        }
    }
    return PQ_OK;
}

int32_t planck_quic_stream_read(
    void *ptr,
    int64_t stream_id,
    uint8_t *out,
    size_t max_bytes,
    size_t *read_out,
    uint32_t *fin_out
) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || !read_out || !fin_out || stream_id < 0) return PQ_ERR_INVALID_ARG;
    *read_out = 0;
    *fin_out = 0;

    pq_stream *s = pq_stream_find(c, stream_id);
    if (!s) return PQ_ERR_STREAM_NOT_FOUND;

    size_t copied = 0;
    while (copied < max_bytes && s->rx_head) {
        pq_chunk *ch = s->rx_head;
        uint32_t avail = ch->len - ch->pos;
        size_t want = max_bytes - copied;
        size_t take = want < avail ? want : avail;
        if (take > 0 && out) {
            memcpy(out + copied, ch->data + ch->pos, take);
        }
        ch->pos += (uint32_t)take;
        copied += take;
        s->rx_bytes -= take;
        if (ch->pos == ch->len) {
            s->rx_head = ch->next;
            if (!s->rx_head) s->rx_tail = NULL;
            pq_chunk_release(c, ch);
        }
    }

    if (copied > 0) {
        ngtcp2_conn_extend_max_offset(c->conn, copied);
        if (!s->rx_fin && !s->peer_reset && !s->closed) {
            (void)ngtcp2_conn_extend_max_stream_offset(c->conn, stream_id, copied);
        }
    }

    if (s->rx_bytes == 0) {
        s->readable_notified = 0;
        s->rx_partial_read = 0;
        *fin_out = s->rx_fin ? 1u : 0u;
        if (s->rx_fin) s->rx_fin_delivered = 1;
        if (s->closed && s->rx_fin) {
            if (!s->peer_reset && !s->peer_stop_sending) {
                pq_stream_unlink_and_free(c, s);
            } else {
                pq_tomb_push_or_evict(c, s);
            }
        }
    } else {
        if (copied > 0) s->rx_partial_read = 1;
        *fin_out = 0u;
    }
    *read_out = copied;
    return PQ_OK;
}

int32_t planck_quic_stream_reset(void *ptr, int64_t stream_id, uint64_t app_code) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || stream_id < 0) return PQ_ERR_INVALID_ARG;
    int rv = ngtcp2_conn_shutdown_stream_write(c->conn, 0, stream_id, app_code);
    if (rv == 0) {
        pq_stream *s = pq_stream_find(c, stream_id);
        if (s) {
            s->tx_closed = 1;
            pq_stream_free_tx(c, s);
        }
    }
    return pq_map_ngtcp2_err(rv);
}

int32_t planck_quic_stream_stop_sending(void *ptr, int64_t stream_id, uint64_t app_code) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || stream_id < 0) return PQ_ERR_INVALID_ARG;
    int rv = ngtcp2_conn_shutdown_stream_read(c->conn, 0, stream_id, app_code);
    if (rv == 0) {
        pq_stream *s = pq_stream_find(c, stream_id);
        if (s) {
            size_t discarded = pq_stream_free_rx(c, s);
            if (discarded > 0) {
                ngtcp2_conn_extend_max_offset(c->conn, discarded);
            }
            s->rx_discarded = 1;
            s->rx_fin = 1;
            s->rx_fin_delivered = 1;
            if (s->closed && !s->peer_reset && !s->peer_stop_sending) {
                pq_stream_unlink_and_free(c, s);
            }
        }
    }
    return pq_map_ngtcp2_err(rv);
}

size_t planck_quic_conn_stream_count(void *ptr) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c) return 0;
    return c->stream_count;
}

int32_t planck_quic_stream_state(void *ptr, int64_t stream_id, pq_stream_state *out) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || !out || stream_id < 0) return PQ_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    pq_stream *s = pq_stream_find(c, stream_id);
    if (!s) return PQ_ERR_STREAM_NOT_FOUND;
    out->readable_bytes = (uint64_t)s->rx_bytes;
    out->tx_queued_bytes = (uint64_t)s->tx_unacked;
    out->tx_writable_bytes = (s->tx_closed || s->tx_fin_queued || s->tx_unacked >= c->max_stream_tx_buf)
        ? 0u
        : (uint64_t)(c->max_stream_tx_buf - s->tx_unacked);
    out->peer_reset_code = s->peer_reset_code;
    out->peer_stop_sending_code = s->peer_stop_sending_code;
    out->rx_fin = s->rx_fin;
    out->tx_fin_queued = s->tx_fin_queued;
    out->tx_fin_sent = s->tx_fin_sent;
    out->peer_reset = s->peer_reset;
    out->peer_stop_sending = s->peer_stop_sending;
    out->closed = s->closed;
    return PQ_OK;
}

uint32_t planck_quic_stream_has_unsent(void *ptr, int64_t stream_id) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || stream_id < 0) return 0u;
    pq_stream *s = pq_stream_find(c, stream_id);
    if (!s || s->tx_closed || s->peer_stop_sending || s->closed) return 0u;
    if (s->tx_unsent > 0 || (s->tx_fin_queued && !s->tx_fin_sent)) return 1u;
    return 0u;
}
