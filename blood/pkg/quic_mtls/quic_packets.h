/*
 * Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
 * Portions adapted from anomalyco/blood pkg/quic/quic_shim.c,
 * Copyright (c) 2026 Anomaly, licensed under the MIT License.
 */

/* -------------------------------------------------------------------------- */
/* Packet pump (read, write, batch write, expiry, close)                      */
/* -------------------------------------------------------------------------- */

int32_t planck_quic_conn_read_pkt(
    void *ptr,
    const uint8_t *pkt,
    size_t pkt_len,
    const pq_addr *local,
    const pq_addr *remote,
    uint64_t now_ns
) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || !pkt || pkt_len == 0 || !local || !remote) {
        return PQ_ERR_INVALID_ARG;
    }
    if (pq_transport_error(c) != PQ_OK) return pq_transport_error(c);

    struct sockaddr_storage lss, rss;
    socklen_t llen = 0, rlen = 0;
    if (pq_addr_to_sockaddr(local, &lss, &llen) != 0 ||
        pq_addr_to_sockaddr(remote, &rss, &rlen) != 0) {
        return PQ_ERR_INVALID_ARG;
    }

    ngtcp2_path path;
    path.local.addr = (struct sockaddr *)&lss;
    path.local.addrlen = llen;
    path.remote.addr = (struct sockaddr *)&rss;
    path.remote.addrlen = rlen;
    path.user_data = NULL;

    ngtcp2_pkt_info pi;
    memset(&pi, 0, sizeof(pi));

    ngtcp2_conn_info ci_before;
    memset(&ci_before, 0, sizeof(ci_before));
    ngtcp2_conn_get_conn_info2(c->conn, &ci_before);

    int rv = ngtcp2_conn_read_pkt(c->conn, &path, &pi, pkt, pkt_len, now_ns);
    if (pq_transport_error(c) != PQ_OK) return pq_transport_error(c);
    if (rv == NGTCP2_ERR_DISCARD_PKT) {
        return PQ_ERR_DISCARD;
    }
    if (rv == 0) {
        ngtcp2_conn_info ci_after;
        memset(&ci_after, 0, sizeof(ci_after));
        ngtcp2_conn_get_conn_info2(c->conn, &ci_after);
        if (ci_after.pkt_recv == ci_before.pkt_recv) {
            return PQ_ERR_DISCARD;
        }
        if (c->blocked_head && ngtcp2_conn_get_max_data_left2(c->conn) > 0) {
            pq_wake_blocked_streams(c);
        }
        return PQ_OK;
    }
    if (rv == NGTCP2_ERR_DRAINING || rv == NGTCP2_ERR_CLOSING) {
        if (!c->closed_event_emitted) {
            c->closed_event_emitted = 1;
            const ngtcp2_ccerr *cc = ngtcp2_conn_get_ccerr2(c->conn);
            uint32_t is_app = (cc && cc->type == NGTCP2_CCERR_TYPE_APPLICATION) ? 1u : 0u;
            pq_push_event(c, PQ_EV_CONNECTION_CLOSED, -1, cc ? cc->error_code : 0u, is_app);
        }
    }
    return pq_map_ngtcp2_err(rv);
}

static int32_t pq_write_one_pkt(
    pq_conn *c,
    uint8_t *out,
    size_t out_cap,
    uint64_t now_ns,
    size_t *written_out,
    pq_addr *remote_out
) {
    *written_out = 0;
    if (remote_out) memset(remote_out, 0, sizeof(*remote_out));
    if (ngtcp2_conn_in_closing_period2(c->conn) || ngtcp2_conn_in_draining_period2(c->conn)) {
        return PQ_OK;
    }

    size_t pkt_cap = out_cap;
    if (pkt_cap > c->max_tx_udp_payload_size) {
        pkt_cap = (size_t)c->max_tx_udp_payload_size;
    }
    if (pkt_cap < NGTCP2_MAX_UDP_PAYLOAD_SIZE) {
        return PQ_ERR_BUF_TOO_SMALL;
    }

    ngtcp2_path_storage ps;
    ngtcp2_path_storage_zero(&ps);
    ngtcp2_pkt_info pi;
    memset(&pi, 0, sizeof(pi));

    int coalescing = 0;
    for (;;) {
        pq_stream *s = c->handshake_completed ? c->writable_head : NULL;
        if (!s) {
            ngtcp2_ssize nwrite = ngtcp2_conn_writev_stream(
                c->conn,
                &ps.path,
                &pi,
                out,
                pkt_cap,
                NULL,
                NGTCP2_WRITE_STREAM_FLAG_NONE,
                -1,
                NULL,
                0,
                now_ns
            );
            if (nwrite < 0) {
                return pq_map_ngtcp2_err((int)nwrite);
            }
            *written_out = (size_t)nwrite;
            if (nwrite > 0) pq_copy_path_remote(&ps.path, remote_out);
            return PQ_OK;
        }

        ngtcp2_vec vecs[4];
        size_t vec_cnt = 0;
        size_t total_vec = 0;
        while (s->tx_send_chunk && s->tx_send_pos == s->tx_send_chunk->len && s->tx_send_chunk->next) {
            s->tx_send_chunk = s->tx_send_chunk->next;
            s->tx_send_pos = 0;
        }
        pq_chunk *ch = s->tx_send_chunk;
        uint32_t pos = s->tx_send_pos;
        while (ch && vec_cnt < 4u) {
            if (ch->len > pos) {
                vecs[vec_cnt].base = ch->data + pos;
                vecs[vec_cnt].len = ch->len - pos;
                total_vec += vecs[vec_cnt].len;
                vec_cnt++;
            }
            ch = ch->next;
            pos = 0;
        }

        uint32_t flags = NGTCP2_WRITE_STREAM_FLAG_NONE;
        int sends_fin = (s->tx_fin_queued && !s->tx_fin_sent && total_vec == s->tx_unsent);
        if (sends_fin) {
            flags |= NGTCP2_WRITE_STREAM_FLAG_FIN;
        }
        if (s->w_next != NULL && total_vec < 1024u) {
            flags |= NGTCP2_WRITE_STREAM_FLAG_MORE;
        }

        ngtcp2_ssize wdatalen = -1;
        ngtcp2_ssize nwrite = ngtcp2_conn_writev_stream(
            c->conn,
            &ps.path,
            &pi,
            out,
            pkt_cap,
            &wdatalen,
            flags,
            s->id,
            vec_cnt > 0 ? vecs : NULL,
            vec_cnt,
            now_ns
        );

        if (wdatalen > 0) {
            size_t adv = (size_t)wdatalen;
            if (adv > s->tx_unsent) adv = s->tx_unsent;
            s->tx_unsent -= adv;
            while (adv > 0 && s->tx_send_chunk) {
                uint32_t avail = s->tx_send_chunk->len - s->tx_send_pos;
                if (adv >= avail) {
                    adv -= avail;
                    if (s->tx_send_chunk->next) {
                        s->tx_send_chunk = s->tx_send_chunk->next;
                        s->tx_send_pos = 0;
                    } else {
                        s->tx_send_pos = s->tx_send_chunk->len;
                    }
                } else {
                    s->tx_send_pos += (uint32_t)adv;
                    adv = 0;
                }
            }
        }
        if (wdatalen >= 0 && sends_fin && s->tx_unsent == 0) {
            s->tx_fin_sent = 1;
        }

        if (nwrite == NGTCP2_ERR_WRITE_MORE) {
            coalescing = 1;
            if (s->tx_unsent == 0 && (!s->tx_fin_queued || s->tx_fin_sent)) {
                pq_writable_remove(c, s);
            } else {
                pq_writable_rotate(c, s);
            }
            continue;
        }
        if (nwrite == NGTCP2_ERR_STREAM_DATA_BLOCKED) {
            pq_blocked_add(c, s);
            continue;
        }
        if (nwrite == NGTCP2_ERR_STREAM_SHUT_WR || nwrite == NGTCP2_ERR_STREAM_NOT_FOUND) {
            s->tx_closed = 1;
            pq_writable_remove(c, s);
            continue;
        }
        if (nwrite < 0) {
            return pq_map_ngtcp2_err((int)nwrite);
        }

        if (s->tx_unsent == 0 && (!s->tx_fin_queued || s->tx_fin_sent)) {
            pq_writable_remove(c, s);
        } else if (wdatalen > 0) {
            pq_writable_rotate(c, s);
        }

        if (nwrite > 0) {
            *written_out = (size_t)nwrite;
            pq_copy_path_remote(&ps.path, remote_out);
            return PQ_OK;
        }

        if (coalescing) {
            ngtcp2_ssize fin_w = ngtcp2_conn_writev_stream(
                c->conn,
                &ps.path,
                &pi,
                out,
                pkt_cap,
                NULL,
                NGTCP2_WRITE_STREAM_FLAG_NONE,
                -1,
                NULL,
                0,
                now_ns
            );
            if (fin_w < 0) return pq_map_ngtcp2_err((int)fin_w);
            *written_out = (size_t)fin_w;
            if (fin_w > 0) pq_copy_path_remote(&ps.path, remote_out);
            return PQ_OK;
        }
        *written_out = 0;
        return PQ_OK;
    }
}

int32_t planck_quic_conn_write_pkt(
    void *ptr,
    uint8_t *out,
    size_t out_cap,
    uint64_t now_ns,
    size_t *written_out
) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || !out || !written_out) return PQ_ERR_INVALID_ARG;
    *written_out = 0;
    if (pq_transport_error(c) != PQ_OK) return pq_transport_error(c);
    int32_t rv = pq_write_one_pkt(c, out, out_cap, now_ns, written_out, NULL);
    if (pq_transport_error(c) != PQ_OK) {
        *written_out = 0;
        return pq_transport_error(c);
    }
    if (rv == PQ_OK && *written_out > 0) {
        ngtcp2_conn_update_pkt_tx_time(c->conn, now_ns);
    }
    return rv;
}

int32_t planck_quic_conn_write_batch(
    void *ptr,
    uint8_t *out,
    size_t out_cap,
    uint32_t *pkt_lens,
    size_t max_pkts,
    pq_addr *pkt_remotes,
    size_t pkt_remotes_cap,
    uint64_t now_ns,
    size_t *pkts_out,
    size_t *bytes_out
) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || !out || !pkt_lens || (pkt_remotes_cap > 0 && !pkt_remotes) ||
        !pkts_out || !bytes_out) {
        return PQ_ERR_INVALID_ARG;
    }
    *pkts_out = 0;
    *bytes_out = 0;
    if (pq_transport_error(c) != PQ_OK) return pq_transport_error(c);
    if (max_pkts == 0) return PQ_OK;

    size_t used = 0;
    size_t count = 0;
    size_t min_space = (size_t)c->max_tx_udp_payload_size;
    if (min_space < NGTCP2_MAX_UDP_PAYLOAD_SIZE) min_space = NGTCP2_MAX_UDP_PAYLOAD_SIZE;

    while (count < max_pkts && (out_cap - used) >= min_space) {
        size_t w = 0;
        pq_addr pkt_remote;
        int want_remote = (pkt_remotes_cap > 0 && count < pkt_remotes_cap);
        int32_t rv = pq_write_one_pkt(
            c,
            out + used,
            out_cap - used,
            now_ns,
            &w,
            want_remote ? &pkt_remote : NULL
        );
        if (pq_transport_error(c) != PQ_OK) rv = pq_transport_error(c);
        if (rv != PQ_OK) {
            if (count > 0) {
                ngtcp2_conn_update_pkt_tx_time(c->conn, now_ns);
                *pkts_out = count;
                *bytes_out = used;
            }
            return rv;
        }
        if (w == 0) break;
        pkt_lens[count] = (uint32_t)w;
        if (want_remote) {
            pkt_remotes[count] = pkt_remote;
        }
        used += w;
        count++;
    }
    if (count > 0) {
        ngtcp2_conn_update_pkt_tx_time(c->conn, now_ns);
    }
    *pkts_out = count;
    *bytes_out = used;
    return PQ_OK;
}

uint64_t planck_quic_conn_expiry(void *ptr) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn) return UINT64_MAX;
    return ngtcp2_conn_get_expiry2(c->conn);
}

int32_t planck_quic_conn_handle_expiry(void *ptr, uint64_t now_ns) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn) return PQ_ERR_INVALID_ARG;
    if (pq_transport_error(c) != PQ_OK) return pq_transport_error(c);
    int rv = ngtcp2_conn_handle_expiry(c->conn, now_ns);
    if (pq_transport_error(c) != PQ_OK) return pq_transport_error(c);
    if (rv == NGTCP2_ERR_IDLE_CLOSE || rv == NGTCP2_ERR_HANDSHAKE_TIMEOUT) {
        if (!c->closed_event_emitted) {
            c->closed_event_emitted = 1;
            pq_push_event(c, PQ_EV_CONNECTION_CLOSED, -1, 0, 0);
        }
    }
    return pq_map_ngtcp2_err(rv);
}

int32_t planck_quic_conn_close(
    void *ptr,
    uint64_t app_code,
    const uint8_t *reason,
    size_t reason_len,
    uint8_t *out,
    size_t out_cap,
    uint64_t now_ns,
    size_t *written_out
) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || !out || out_cap < NGTCP2_MAX_UDP_PAYLOAD_SIZE || !written_out) {
        return PQ_ERR_INVALID_ARG;
    }
    *written_out = 0;
    if (pq_transport_error(c) != PQ_OK) return pq_transport_error(c);
    if (ngtcp2_conn_in_draining_period2(c->conn)) {
        return PQ_OK;
    }
    ngtcp2_ccerr ccerr;
    ngtcp2_ccerr_default(&ccerr);
    ngtcp2_ccerr_set_application_error(&ccerr, app_code, reason, reason_len);

    ngtcp2_path_storage ps;
    ngtcp2_path_storage_zero(&ps);
    ngtcp2_pkt_info pi;
    memset(&pi, 0, sizeof(pi));

    ngtcp2_ssize nwrite = ngtcp2_conn_write_connection_close(
        c->conn,
        &ps.path,
        &pi,
        out,
        out_cap,
        &ccerr,
        now_ns
    );
    if (pq_transport_error(c) != PQ_OK) {
        *written_out = 0;
        return pq_transport_error(c);
    }
    if (nwrite < 0) {
        return pq_map_ngtcp2_err((int)nwrite);
    }
    *written_out = (size_t)nwrite;
    return PQ_OK;
}

/*
 * Emits a QUIC transport/TLS-alert CONNECTION_CLOSE carrying the connection's
 * recorded `ngtcp2_ccerr` (e.g. TLS `certificate_required` or `bad_certificate`)
 * so peers learn of mTLS handshake rejection immediately rather than waiting
 * for handshake timeout.
 */
int32_t planck_quic_conn_close_ccerr(
    void *ptr,
    uint8_t *out,
    size_t out_cap,
    uint64_t now_ns,
    size_t *written_out
) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !c->conn || !out || out_cap < NGTCP2_MAX_UDP_PAYLOAD_SIZE || !written_out) {
        return PQ_ERR_INVALID_ARG;
    }
    *written_out = 0;
    if (ngtcp2_conn_in_draining_period2(c->conn)) {
        return PQ_OK;
    }
    ngtcp2_ccerr ccerr;
    ngtcp2_ccerr_default(&ccerr);
    const ngtcp2_ccerr *recorded = ngtcp2_conn_get_ccerr2(c->conn);
    if (recorded && recorded->error_code != 0) {
        ccerr = *recorded;
    } else if (c->pin_failed) {
        ngtcp2_ccerr_set_tls_alert(&ccerr, SSL_AD_BAD_CERTIFICATE, NULL, 0);
    } else if (c->no_peer_cert_failed) {
        ngtcp2_ccerr_set_tls_alert(&ccerr, SSL_AD_CERTIFICATE_REQUIRED, NULL, 0);
    } else {
        ngtcp2_ccerr_set_tls_alert(&ccerr, SSL_AD_HANDSHAKE_FAILURE, NULL, 0);
    }

    ngtcp2_path_storage ps;
    ngtcp2_path_storage_zero(&ps);
    ngtcp2_pkt_info pi;
    memset(&pi, 0, sizeof(pi));

    ngtcp2_ssize nwrite = ngtcp2_conn_write_connection_close(
        c->conn,
        &ps.path,
        &pi,
        out,
        out_cap,
        &ccerr,
        now_ns
    );
    if (nwrite < 0) {
        return pq_map_ngtcp2_err((int)nwrite);
    }
    *written_out = (size_t)nwrite;
    return PQ_OK;
}
