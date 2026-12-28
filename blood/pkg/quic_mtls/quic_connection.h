/*
 * Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
 * Portions adapted from anomalyco/blood pkg/quic/quic_shim.c,
 * Copyright (c) 2026 Anomaly, licensed under the MIT License.
 */

static int pq_apply_settings_and_params(
    ngtcp2_settings *settings,
    ngtcp2_transport_params *params,
    const pq_transport_cfg *cfg,
    uint64_t now_ns,
    int is_server
) {
    ngtcp2_settings_default(settings);
    settings->initial_ts = now_ns;
    if (cfg->cc_algo == 0) {
        settings->cc_algo = NGTCP2_CC_ALGO_RENO;
    } else if (cfg->cc_algo == 2) {
        settings->cc_algo = NGTCP2_CC_ALGO_BBR;
    } else {
        settings->cc_algo = NGTCP2_CC_ALGO_CUBIC;
    }
    size_t max_tx = (size_t)cfg->max_udp_payload_size;
    if (max_tx < NGTCP2_MAX_UDP_PAYLOAD_SIZE) max_tx = NGTCP2_MAX_UDP_PAYLOAD_SIZE;
    if (max_tx > NGTCP2_MAX_TX_UDP_PAYLOAD_SIZE) max_tx = NGTCP2_MAX_TX_UDP_PAYLOAD_SIZE;
    settings->max_tx_udp_payload_size = max_tx;
    if (cfg->handshake_timeout_ns > 0) {
        settings->handshake_timeout = cfg->handshake_timeout_ns;
    }
    uint64_t max_win = cfg->initial_max_data * 2u;
    if (max_win < 32u * 1024u * 1024u) max_win = 32u * 1024u * 1024u;
    settings->max_window = max_win;

    uint64_t max_swin = cfg->initial_max_stream_data_bidi_local * 2u;
    if (max_swin < 16u * 1024u * 1024u) max_swin = 16u * 1024u * 1024u;
    settings->max_stream_window = max_swin;

    ngtcp2_transport_params_default(params);
    params->max_idle_timeout = cfg->max_idle_timeout_ns;
    params->initial_max_data = cfg->initial_max_data;
    params->initial_max_stream_data_bidi_local = cfg->initial_max_stream_data_bidi_local;
    params->initial_max_stream_data_bidi_remote = cfg->initial_max_stream_data_bidi_remote;
    params->initial_max_stream_data_uni = cfg->initial_max_stream_data_uni;
    params->initial_max_streams_bidi = cfg->initial_max_streams_bidi;
    params->initial_max_streams_uni = cfg->initial_max_streams_uni;
    params->max_udp_payload_size = (uint64_t)max_tx;
    params->active_connection_id_limit = 8;
    params->grease_quic_bit = cfg->grease_quic_bit ? 1u : 0u;
    if (is_server) {
        params->disable_active_migration = 1;
        if (RAND_bytes(params->stateless_reset_token, NGTCP2_STATELESS_RESET_TOKENLEN) != 1) {
            params->stateless_reset_token_present = 0;
            return -1;
        }
        params->stateless_reset_token_present = 1;
    }
    return 0;
}

static void pq_fill_callbacks(ngtcp2_callbacks *cb, int is_server) {
    memset(cb, 0, sizeof(*cb));
    if (is_server) {
        cb->recv_client_initial = ngtcp2_crypto_recv_client_initial_cb;
    } else {
        cb->client_initial = ngtcp2_crypto_client_initial_cb;
        cb->recv_retry = ngtcp2_crypto_recv_retry_cb;
    }
    cb->recv_crypto_data = ngtcp2_crypto_recv_crypto_data_cb;
    cb->handshake_completed = pq_handshake_completed_cb;
    cb->handshake_confirmed = pq_handshake_confirmed_cb;
    cb->encrypt = ngtcp2_crypto_encrypt_cb;
    cb->decrypt = ngtcp2_crypto_decrypt_cb;
    cb->hp_mask = ngtcp2_crypto_hp_mask_cb;
    cb->update_key = ngtcp2_crypto_update_key_cb;
    cb->delete_crypto_aead_ctx = ngtcp2_crypto_delete_crypto_aead_ctx_cb;
    cb->delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb;
    cb->get_path_challenge_data2 = ngtcp2_crypto_get_path_challenge_data2_cb;
    cb->version_negotiation = ngtcp2_crypto_version_negotiation_cb;
    cb->rand = pq_rand_cb;
    cb->get_new_connection_id = pq_get_new_cid_cb;
    cb->remove_connection_id = pq_remove_cid_cb;
    cb->stream_open = pq_stream_open_cb;
    cb->recv_stream_data = pq_recv_stream_data_cb;
    cb->acked_stream_data_offset = pq_acked_stream_data_offset_cb;
    cb->extend_max_stream_data = pq_extend_max_stream_data_cb;
    cb->stream_reset = pq_stream_reset_cb;
    cb->recv_stop_sending = pq_recv_stop_sending_cb;
    cb->stream_close = pq_stream_close_cb;
}

static pq_conn *pq_conn_alloc_base(const pq_addr *local, const pq_addr *remote, const pq_transport_cfg *cfg, int is_server) {
    pq_conn *c = (pq_conn *)calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->is_server = is_server ? 1u : 0u;
    c->max_tx_udp_payload_size = cfg->max_udp_payload_size >= NGTCP2_MAX_UDP_PAYLOAD_SIZE
        ? cfg->max_udp_payload_size
        : NGTCP2_MAX_UDP_PAYLOAD_SIZE;
    c->max_stream_tx_buf = cfg->initial_max_stream_data_bidi_local;
    if (c->max_stream_tx_buf < 256u * 1024u) c->max_stream_tx_buf = 256u * 1024u;
    if (c->max_stream_tx_buf > PQ_MAX_TX_BUF_PER_STREAM) c->max_stream_tx_buf = PQ_MAX_TX_BUF_PER_STREAM;

    if (pq_addr_to_sockaddr(local, &c->local_ss, &c->local_len) != 0 ||
        pq_addr_to_sockaddr(remote, &c->remote_ss, &c->remote_len) != 0) {
        free(c);
        return NULL;
    }
    c->conn_ref.get_conn = pq_get_conn_cb;
    c->conn_ref.user_data = c;
    return c;
}

void planck_quic_conn_free(void *ptr) {
    if (!ptr) return;
    pq_conn *c = (pq_conn *)ptr;
    if (c->ssl) {
        SSL_set_app_data(c->ssl, NULL);
    }
    if (c->conn) {
        ngtcp2_conn_del(c->conn);
        c->conn = NULL;
    }
    if (c->ossl_ctx) {
        ngtcp2_crypto_ossl_ctx_del(c->ossl_ctx);
        c->ossl_ctx = NULL;
    }
    if (c->ssl) {
        SSL_free(c->ssl);
        c->ssl = NULL;
    }
    if (c->tls_ctx) {
        pq_tls_release(c->tls_ctx);
        c->tls_ctx = NULL;
    }
    for (size_t i = 0; i < c->bucket_cap; i++) {
        pq_stream *s = c->buckets[i];
        while (s) {
            pq_stream *next = s->hash_next;
            pq_stream_free_all(c, s);
            s = next;
        }
    }
    free(c->buckets);
    pq_chunk *ch = c->free_small;
    while (ch) { pq_chunk *next = ch->next; free(ch); ch = next; }
    ch = c->free_med;
    while (ch) { pq_chunk *next = ch->next; free(ch); ch = next; }
    ch = c->free_large;
    while (ch) { pq_chunk *next = ch->next; free(ch); ch = next; }
    free(c->rx_slab);
    free(c->events);
    free(c);
}

void *planck_quic_conn_client_new(
    void *tls_ctx_ptr,
    const uint8_t *server_name,
    size_t server_name_len,
    uint32_t has_pinned_fp,
    const uint8_t *pinned_fp32,
    const pq_addr *local,
    const pq_addr *remote,
    const pq_transport_cfg *cfg,
    uint64_t now_ns,
    uint8_t *err_buf,
    size_t err_cap,
    size_t *err_len
) {
    if (err_len) *err_len = 0;
    pq_tls_ctx *tctx = (pq_tls_ctx *)tls_ctx_ptr;
    if (!tctx || tctx->is_server || !local || !remote || !cfg ||
        (has_pinned_fp && !pinned_fp32)) {
        pq_set_err(err_buf, err_cap, err_len, "invalid client connection arguments");
        return NULL;
    }

    pq_conn *c = pq_conn_alloc_base(local, remote, cfg, 0);
    if (!c) {
        pq_set_err(err_buf, err_cap, err_len, "invalid address or out of memory");
        return NULL;
    }
    if (has_pinned_fp) {
        memcpy(c->pinned_fp, pinned_fp32, 32u);
        c->has_pinned_fp = 1;
    }

    c->ssl = SSL_new(tctx->ssl_ctx);
    if (!c->ssl) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "SSL_new failed");
        planck_quic_conn_free(c);
        return NULL;
    }
    c->tls_ctx = pq_tls_retain(tctx);
    SSL_set_app_data(c->ssl, &c->conn_ref);
    SSL_set_connect_state(c->ssl);

    /* Optional DNS SNI (Planck verifies by leaf fingerprint, not CA/SAN hostname). */
    if (server_name && server_name_len > 0) {
        char host_buf[512];
        if (server_name_len >= sizeof(host_buf) || memchr(server_name, 0, server_name_len) != NULL) {
            pq_set_err(err_buf, err_cap, err_len, "invalid server_name");
            planck_quic_conn_free(c);
            return NULL;
        }
        memcpy(host_buf, server_name, server_name_len);
        host_buf[server_name_len] = '\0';
        if (SSL_set_tlsext_host_name(c->ssl, host_buf) != 1) {
            pq_set_ossl_err(err_buf, err_cap, err_len, "SSL_set_tlsext_host_name failed");
            planck_quic_conn_free(c);
            return NULL;
        }
    }

    if (ngtcp2_crypto_ossl_configure_client_session(c->ssl) != 0) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "ngtcp2_crypto_ossl_configure_client_session failed");
        planck_quic_conn_free(c);
        return NULL;
    }
    if (ngtcp2_crypto_ossl_ctx_new(&c->ossl_ctx, c->ssl) != 0) {
        pq_set_err(err_buf, err_cap, err_len, "ngtcp2_crypto_ossl_ctx_new failed");
        planck_quic_conn_free(c);
        return NULL;
    }

    ngtcp2_cid dcid, scid;
    dcid.datalen = PQ_SCID_LEN;
    scid.datalen = PQ_SCID_LEN;
    if (RAND_bytes(dcid.data, (int)dcid.datalen) != 1 ||
        RAND_bytes(scid.data, (int)scid.datalen) != 1) {
        pq_set_err(err_buf, err_cap, err_len, "RAND_bytes failed");
        planck_quic_conn_free(c);
        return NULL;
    }

    ngtcp2_callbacks cb;
    ngtcp2_settings settings;
    ngtcp2_transport_params params;
    pq_fill_callbacks(&cb, 0);
    if (pq_apply_settings_and_params(&settings, &params, cfg, now_ns, 0) != 0) {
        pq_set_err(err_buf, err_cap, err_len, "RAND_bytes failed");
        planck_quic_conn_free(c);
        return NULL;
    }
    settings.rand_ctx.native_handle = c;

    ngtcp2_path path;
    path.local.addr = (struct sockaddr *)&c->local_ss;
    path.local.addrlen = c->local_len;
    path.remote.addr = (struct sockaddr *)&c->remote_ss;
    path.remote.addrlen = c->remote_len;
    path.user_data = NULL;

    int rv = ngtcp2_conn_client_new(
        &c->conn,
        &dcid,
        &scid,
        &path,
        NGTCP2_PROTO_VER_V1,
        &cb,
        &settings,
        &params,
        NULL,
        c
    );
    if (rv != 0) {
        pq_set_err(err_buf, err_cap, err_len, ngtcp2_strerror(rv));
        planck_quic_conn_free(c);
        return NULL;
    }
    if (c->rng_failed) {
        pq_set_err(err_buf, err_cap, err_len, "RAND_bytes failed");
        planck_quic_conn_free(c);
        return NULL;
    }
    ngtcp2_conn_set_tls_native_handle(c->conn, c->ossl_ctx);
    if (cfg->keep_alive_ns > 0) {
        ngtcp2_conn_set_keep_alive_timeout(c->conn, cfg->keep_alive_ns);
    }
    return c;
}

void *planck_quic_conn_server_new(
    void *tls_ctx_ptr,
    const uint8_t *initial_pkt,
    size_t initial_len,
    const pq_addr *local,
    const pq_addr *remote,
    const pq_transport_cfg *cfg,
    uint64_t now_ns,
    uint8_t *err_buf,
    size_t err_cap,
    size_t *err_len
) {
    if (err_len) *err_len = 0;
    pq_tls_ctx *tctx = (pq_tls_ctx *)tls_ctx_ptr;
    if (!tctx || !tctx->is_server || !initial_pkt || initial_len < NGTCP2_MAX_UDP_PAYLOAD_SIZE ||
        !local || !remote || !cfg) {
        pq_set_err(err_buf, err_cap, err_len, "invalid server connection arguments or Initial < 1200B");
        return NULL;
    }

    ngtcp2_pkt_hd hd;
    int accept_rv = ngtcp2_accept(&hd, initial_pkt, initial_len);
    if (accept_rv != 0) {
        pq_set_err(err_buf, err_cap, err_len, ngtcp2_strerror(accept_rv));
        return NULL;
    }
    if (hd.version != NGTCP2_PROTO_VER_V1) {
        pq_set_err(err_buf, err_cap, err_len, "unsupported QUIC version");
        return NULL;
    }
    if (hd.type != NGTCP2_PKT_INITIAL) {
        pq_set_err(err_buf, err_cap, err_len, "new server connection requires a client Initial packet");
        return NULL;
    }
    if (hd.dcid.datalen < 8u) {
        pq_set_err(err_buf, err_cap, err_len, "client Initial DCID must be at least 8 bytes");
        return NULL;
    }

    pq_conn *c = pq_conn_alloc_base(local, remote, cfg, 1);
    if (!c) {
        pq_set_err(err_buf, err_cap, err_len, "invalid address or out of memory");
        return NULL;
    }

    c->ssl = SSL_new(tctx->ssl_ctx);
    if (!c->ssl) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "SSL_new failed");
        planck_quic_conn_free(c);
        return NULL;
    }
    c->tls_ctx = pq_tls_retain(tctx);
    SSL_set_app_data(c->ssl, &c->conn_ref);
    SSL_set_accept_state(c->ssl);

    if (ngtcp2_crypto_ossl_configure_server_session(c->ssl) != 0) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "ngtcp2_crypto_ossl_configure_server_session failed");
        planck_quic_conn_free(c);
        return NULL;
    }
    if (ngtcp2_crypto_ossl_ctx_new(&c->ossl_ctx, c->ssl) != 0) {
        pq_set_err(err_buf, err_cap, err_len, "ngtcp2_crypto_ossl_ctx_new failed");
        planck_quic_conn_free(c);
        return NULL;
    }

    ngtcp2_cid scid;
    scid.datalen = PQ_SCID_LEN;
    if (RAND_bytes(scid.data, (int)scid.datalen) != 1) {
        pq_set_err(err_buf, err_cap, err_len, "RAND_bytes failed");
        planck_quic_conn_free(c);
        return NULL;
    }

    ngtcp2_callbacks cb;
    ngtcp2_settings settings;
    ngtcp2_transport_params params;
    pq_fill_callbacks(&cb, 1);
    if (pq_apply_settings_and_params(&settings, &params, cfg, now_ns, 1) != 0) {
        pq_set_err(err_buf, err_cap, err_len, "RAND_bytes failed");
        planck_quic_conn_free(c);
        return NULL;
    }
    settings.rand_ctx.native_handle = c;
    params.original_dcid = hd.dcid;
    params.original_dcid_present = 1;

    ngtcp2_path path;
    path.local.addr = (struct sockaddr *)&c->local_ss;
    path.local.addrlen = c->local_len;
    path.remote.addr = (struct sockaddr *)&c->remote_ss;
    path.remote.addrlen = c->remote_len;
    path.user_data = NULL;

    int rv = ngtcp2_conn_server_new(
        &c->conn,
        &hd.scid,
        &scid,
        &path,
        hd.version,
        &cb,
        &settings,
        &params,
        NULL,
        c
    );
    if (rv != 0) {
        pq_set_err(err_buf, err_cap, err_len, ngtcp2_strerror(rv));
        planck_quic_conn_free(c);
        return NULL;
    }
    if (c->rng_failed) {
        pq_set_err(err_buf, err_cap, err_len, "RAND_bytes failed");
        planck_quic_conn_free(c);
        return NULL;
    }
    ngtcp2_conn_set_tls_native_handle(c->conn, c->ossl_ctx);
    if (cfg->keep_alive_ns > 0) {
        ngtcp2_conn_set_keep_alive_timeout(c->conn, cfg->keep_alive_ns);
    }

    ngtcp2_pkt_info pi;
    memset(&pi, 0, sizeof(pi));
    int read_rv = ngtcp2_conn_read_pkt(c->conn, &path, &pi, initial_pkt, initial_len, now_ns);
    if (pq_transport_error(c) != PQ_OK) {
        pq_set_err(err_buf, err_cap, err_len, "handshake verification failed");
        planck_quic_conn_free(c);
        return NULL;
    }
    if (read_rv != 0) {
        pq_set_err(err_buf, err_cap, err_len, ngtcp2_strerror(read_rv));
        planck_quic_conn_free(c);
        return NULL;
    }
    ngtcp2_conn_info ci;
    memset(&ci, 0, sizeof(ci));
    ngtcp2_conn_get_conn_info2(c->conn, &ci);
    if (ci.pkt_recv == 0) {
        pq_set_err(err_buf, err_cap, err_len, "initial packet discarded");
        planck_quic_conn_free(c);
        return NULL;
    }
    return c;
}
