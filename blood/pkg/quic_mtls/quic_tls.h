/*
 * Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
 * Portions adapted from anomalyco/blood pkg/quic/quic_shim.c,
 * Copyright (c) 2026 Anomaly, licensed under the MIT License.
 */

/* -------------------------------------------------------------------------- */
/* Reusable TLS context + forward declaration of pq_conn for verify callback  */
/* -------------------------------------------------------------------------- */

typedef struct {
    SSL_CTX *ssl_ctx;
    uint8_t *alpn_wire;
    size_t alpn_wire_len;
    _Atomic uint64_t refs;
    uint32_t is_server;
    uint32_t require_client_cert;
} pq_tls_ctx;

typedef struct pq_chunk {
    struct pq_chunk *next;
    uint32_t cap;
    uint32_t len;
    uint32_t pos;
    uint8_t data[];
} pq_chunk;

typedef struct pq_stream {
    int64_t id;
    struct pq_stream *hash_next;

    struct pq_stream *w_prev;
    struct pq_stream *w_next;
    uint8_t in_writable;

    pq_chunk *tx_head;
    pq_chunk *tx_tail;
    pq_chunk *tx_send_chunk;
    uint32_t tx_send_pos;
    size_t tx_unacked;
    size_t tx_unsent;

    pq_chunk *rx_head;
    pq_chunk *rx_tail;
    size_t rx_bytes;

    uint64_t peer_reset_code;
    uint64_t peer_stop_sending_code;
    uint8_t tx_fin_queued;
    uint8_t tx_fin_sent;
    uint8_t tx_blocked;
    uint8_t tx_closed;
    uint8_t tx_write_stalled;
    uint8_t rx_fin;
    uint8_t rx_fin_delivered;
    uint8_t rx_fin_notified;
    uint8_t rx_partial_read;
    uint8_t rx_discarded;
    uint8_t peer_reset;
    uint8_t peer_stop_sending;
    uint8_t closed;
    uint8_t in_tombstone;
    uint8_t readable_notified;
} pq_stream;

typedef struct {
    ngtcp2_conn *conn;
    ngtcp2_crypto_ossl_ctx *ossl_ctx;
    ngtcp2_crypto_conn_ref conn_ref;
    SSL *ssl;
    pq_tls_ctx *tls_ctx;
    uint32_t is_server;
    uint32_t handshake_completed;
    uint32_t handshake_confirmed;
    uint32_t closed_event_emitted;
    uint32_t rng_failed;
    uint32_t alpn_failed;
    uint32_t pin_failed;
    uint32_t no_peer_cert_failed;
    uint32_t has_pinned_fp;
    uint32_t has_peer_fp;
    uint8_t pinned_fp[32];
    uint8_t peer_fp[32];
    uint64_t max_tx_udp_payload_size;
    uint64_t max_stream_tx_buf;

    struct sockaddr_storage local_ss;
    socklen_t local_len;
    struct sockaddr_storage remote_ss;
    socklen_t remote_len;

    pq_chunk *free_small;
    pq_chunk *free_med;
    pq_chunk *free_large;
    uint32_t free_small_count;
    uint32_t free_med_count;
    uint32_t free_large_count;

    uint8_t *rx_slab;
    size_t rx_slab_pkts;

    pq_stream **buckets;
    size_t bucket_cap;
    size_t stream_count;

    pq_stream *writable_head;
    pq_stream *writable_tail;
    pq_stream *blocked_head;
    pq_stream *blocked_tail;

    pq_stream *tomb_head;
    pq_stream *tomb_tail;
    uint32_t tomb_count;

    pq_event *events;
    size_t ev_cap;
    size_t ev_head;
    size_t ev_len;
} pq_conn;

static pq_tls_ctx *pq_tls_retain(pq_tls_ctx *ctx) {
    if (!ctx) return NULL;
    uint64_t cur = atomic_load_explicit(&ctx->refs, memory_order_relaxed);
    for (;;) {
        if (cur == 0 || cur == UINT64_MAX) abort();
        if (atomic_compare_exchange_weak_explicit(
                &ctx->refs, &cur, cur + 1, memory_order_relaxed, memory_order_relaxed)) {
            return ctx;
        }
    }
}

static void pq_tls_release(pq_tls_ctx *ctx) {
    if (!ctx) return;
    uint64_t prev = atomic_fetch_sub_explicit(&ctx->refs, 1, memory_order_acq_rel);
    if (prev == 0) abort();
    if (prev == 1) {
        if (ctx->ssl_ctx) SSL_CTX_free(ctx->ssl_ctx);
        free(ctx->alpn_wire);
        free(ctx);
    }
}

static int pq_load_cert_and_key_into_ctx(
    SSL_CTX *ssl_ctx,
    const uint8_t *cert_pem,
    size_t cert_len,
    const uint8_t *key_pem,
    size_t key_len,
    uint8_t *err_buf,
    size_t err_cap,
    size_t *err_len
) {
    if (!cert_pem || cert_len == 0 || cert_len > (size_t)INT_MAX ||
        !key_pem || key_len == 0 || key_len > (size_t)INT_MAX) {
        pq_set_err(err_buf, err_cap, err_len, "invalid PEM certificate or private key");
        return 0;
    }
    BIO *cbio = BIO_new_mem_buf(cert_pem, (int)cert_len);
    if (!cbio) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "BIO_new_mem_buf failed");
        return 0;
    }
    X509 *leaf = PEM_read_bio_X509(cbio, NULL, NULL, NULL);
    if (!leaf) {
        BIO_free(cbio);
        pq_set_ossl_err(err_buf, err_cap, err_len, "invalid certificate PEM");
        return 0;
    }
    if (SSL_CTX_use_certificate(ssl_ctx, leaf) != 1) {
        X509_free(leaf);
        BIO_free(cbio);
        pq_set_ossl_err(err_buf, err_cap, err_len, "SSL_CTX_use_certificate failed");
        return 0;
    }
    X509_free(leaf);
    for (;;) {
        X509 *chain = PEM_read_bio_X509(cbio, NULL, NULL, NULL);
        if (!chain) break;
        if (SSL_CTX_add_extra_chain_cert(ssl_ctx, chain) != 1) {
            X509_free(chain);
            BIO_free(cbio);
            pq_set_ossl_err(err_buf, err_cap, err_len, "SSL_CTX_add_extra_chain_cert failed");
            return 0;
        }
    }
    BIO_free(cbio);
    ERR_clear_error();

    BIO *kbio = BIO_new_mem_buf(key_pem, (int)key_len);
    if (!kbio) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "BIO_new_mem_buf failed");
        return 0;
    }
    EVP_PKEY *pkey = PEM_read_bio_PrivateKey(kbio, NULL, NULL, NULL);
    BIO_free(kbio);
    if (!pkey) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "invalid private key PEM");
        return 0;
    }
    int ok = SSL_CTX_use_PrivateKey(ssl_ctx, pkey);
    EVP_PKEY_free(pkey);
    if (ok != 1 || SSL_CTX_check_private_key(ssl_ctx) != 1) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "private key does not match certificate");
        return 0;
    }
    return 1;
}

/*
 * Peer certificate verification callback replacing CA chain verification with
 * Planck's SHA-256 leaf fingerprint pinning model.
 *
 * - On the server (`SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT`), OpenSSL
 *   rejects clients that omit a certificate before calling this callback, and
 *   verifies the TLS 1.3 CertificateVerify proof-of-possession signature.
 * - At depth == 0 (leaf certificate), we compute the leaf SHA-256 fingerprint
 *   and enforce `c->pinned_fp` in constant time (`CRYPTO_memcmp`) if configured.
 *   On mismatch we fail immediately with `X509_V_ERR_APPLICATION_VERIFICATION`
 *   so OpenSSL aborts the TLS 1.3 handshake with a fatal alert.
 */
static int pq_verify_peer_cb(int preverify_ok, X509_STORE_CTX *store_ctx) {
    (void)preverify_ok;
    if (!store_ctx) return 0;

    SSL *ssl = (SSL *)X509_STORE_CTX_get_ex_data(store_ctx, SSL_get_ex_data_X509_STORE_CTX_idx());
    if (!ssl) return 0;
    ngtcp2_crypto_conn_ref *ref = (ngtcp2_crypto_conn_ref *)SSL_get_app_data(ssl);
    if (!ref || !ref->user_data) return 0;
    pq_conn *c = (pq_conn *)ref->user_data;

    int depth = X509_STORE_CTX_get_error_depth(store_ctx);
    if (depth > 0) {
        /* Intermediate/root chain certs are not trusted by CA; wait for leaf at depth 0. */
        return 1;
    }

    X509 *cert = X509_STORE_CTX_get_current_cert(store_ctx);
    if (!cert) {
        c->no_peer_cert_failed = 1;
        X509_STORE_CTX_set_error(store_ctx, X509_V_ERR_APPLICATION_VERIFICATION);
        return 0;
    }

    unsigned int fp_len = 0;
    if (X509_digest(cert, EVP_sha256(), c->peer_fp, &fp_len) != 1 || fp_len != 32u) {
        X509_STORE_CTX_set_error(store_ctx, X509_V_ERR_APPLICATION_VERIFICATION);
        return 0;
    }
    c->has_peer_fp = 1;

    if (c->has_pinned_fp && CRYPTO_memcmp(c->peer_fp, c->pinned_fp, 32u) != 0) {
        c->pin_failed = 1;
        X509_STORE_CTX_set_error(store_ctx, X509_V_ERR_APPLICATION_VERIFICATION);
        return 0;
    }
    return 1;
}

static int pq_alpn_select_cb(
    SSL *ssl,
    const unsigned char **out,
    unsigned char *outlen,
    const unsigned char *in,
    unsigned int inlen,
    void *arg
) {
    (void)ssl;
    pq_tls_ctx *ctx = (pq_tls_ctx *)arg;
    if (!ctx || !ctx->alpn_wire || ctx->alpn_wire_len == 0) {
        return SSL_TLSEXT_ERR_ALERT_FATAL;
    }
    unsigned char *selected = NULL;
    unsigned char selected_len = 0;
    int rv = SSL_select_next_proto(
        &selected,
        &selected_len,
        ctx->alpn_wire,
        (unsigned int)ctx->alpn_wire_len,
        in,
        inlen
    );
    if (rv != OPENSSL_NPN_NEGOTIATED) {
        return SSL_TLSEXT_ERR_ALERT_FATAL;
    }
    *out = selected;
    *outlen = selected_len;
    return SSL_TLSEXT_ERR_OK;
}

void *planck_quic_tls_client_new(
    const uint8_t *cert_pem,
    size_t cert_len,
    const uint8_t *key_pem,
    size_t key_len,
    uint32_t has_client_cert,
    const uint8_t *alpn_wire,
    size_t alpn_len,
    uint8_t *err_buf,
    size_t err_cap,
    size_t *err_len
) {
    if (err_len) *err_len = 0;
    if (pq_ensure_init() != 0) {
        pq_set_err(err_buf, err_cap, err_len, "ngtcp2_crypto_ossl_init failed");
        return NULL;
    }
    if (!alpn_wire || alpn_len == 0 || alpn_len > 65535u) {
        pq_set_err(err_buf, err_cap, err_len, "invalid ALPN list");
        return NULL;
    }

    pq_tls_ctx *ctx = (pq_tls_ctx *)calloc(1, sizeof(*ctx));
    if (!ctx) {
        pq_set_err(err_buf, err_cap, err_len, "out of memory");
        return NULL;
    }
    atomic_init(&ctx->refs, 1);
    ctx->is_server = 0;

    ctx->ssl_ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx->ssl_ctx) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "SSL_CTX_new failed");
        free(ctx);
        return NULL;
    }
    SSL_CTX_set_mode(ctx->ssl_ctx, SSL_MODE_RELEASE_BUFFERS);
    SSL_CTX_set_session_cache_mode(ctx->ssl_ctx, SSL_SESS_CACHE_OFF);
    if (SSL_CTX_set_min_proto_version(ctx->ssl_ctx, TLS1_3_VERSION) != 1 ||
        SSL_CTX_set_max_proto_version(ctx->ssl_ctx, TLS1_3_VERSION) != 1) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "failed to pin TLS 1.3");
        goto fail;
    }

    if (SSL_CTX_set_alpn_protos(ctx->ssl_ctx, alpn_wire, (unsigned int)alpn_len) != 0) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "SSL_CTX_set_alpn_protos failed");
        goto fail;
    }

    if (has_client_cert) {
        if (!pq_load_cert_and_key_into_ctx(ctx->ssl_ctx, cert_pem, cert_len, key_pem, key_len, err_buf, err_cap, err_len)) {
            goto fail;
        }
    }

    /* Always verify peer via Planck's fingerprint callback (replaces CA verification). */
    SSL_CTX_set_verify(ctx->ssl_ctx, SSL_VERIFY_PEER, pq_verify_peer_cb);

    ctx->alpn_wire = (uint8_t *)malloc(alpn_len);
    if (!ctx->alpn_wire) {
        pq_set_err(err_buf, err_cap, err_len, "out of memory");
        goto fail;
    }
    memcpy(ctx->alpn_wire, alpn_wire, alpn_len);
    ctx->alpn_wire_len = alpn_len;
    return ctx;

fail:
    pq_tls_release(ctx);
    return NULL;
}

void *planck_quic_tls_server_new(
    const uint8_t *cert_pem,
    size_t cert_len,
    const uint8_t *key_pem,
    size_t key_len,
    const uint8_t *alpn_wire,
    size_t alpn_len,
    uint32_t require_client_cert,
    uint8_t *err_buf,
    size_t err_cap,
    size_t *err_len
) {
    if (err_len) *err_len = 0;
    if (pq_ensure_init() != 0) {
        pq_set_err(err_buf, err_cap, err_len, "ngtcp2_crypto_ossl_init failed");
        return NULL;
    }
    if (!alpn_wire || alpn_len == 0 || alpn_len > 65535u) {
        pq_set_err(err_buf, err_cap, err_len, "invalid server ALPN config");
        return NULL;
    }

    pq_tls_ctx *ctx = (pq_tls_ctx *)calloc(1, sizeof(*ctx));
    if (!ctx) {
        pq_set_err(err_buf, err_cap, err_len, "out of memory");
        return NULL;
    }
    atomic_init(&ctx->refs, 1);
    ctx->is_server = 1;
    ctx->require_client_cert = require_client_cert ? 1u : 0u;
    ctx->alpn_wire = (uint8_t *)malloc(alpn_len);
    if (!ctx->alpn_wire) {
        free(ctx);
        pq_set_err(err_buf, err_cap, err_len, "out of memory");
        return NULL;
    }
    memcpy(ctx->alpn_wire, alpn_wire, alpn_len);
    ctx->alpn_wire_len = alpn_len;

    ctx->ssl_ctx = SSL_CTX_new(TLS_server_method());
    if (!ctx->ssl_ctx) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "SSL_CTX_new failed");
        goto fail;
    }
    if (SSL_CTX_set_min_proto_version(ctx->ssl_ctx, TLS1_3_VERSION) != 1 ||
        SSL_CTX_set_max_proto_version(ctx->ssl_ctx, TLS1_3_VERSION) != 1) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "failed to pin TLS 1.3");
        goto fail;
    }

    if (!pq_load_cert_and_key_into_ctx(ctx->ssl_ctx, cert_pem, cert_len, key_pem, key_len, err_buf, err_cap, err_len)) {
        goto fail;
    }

    SSL_CTX_set_mode(ctx->ssl_ctx, SSL_MODE_RELEASE_BUFFERS);
    SSL_CTX_set_session_cache_mode(ctx->ssl_ctx, SSL_SESS_CACHE_OFF);
    SSL_CTX_set_num_tickets(ctx->ssl_ctx, 0);
    SSL_CTX_set_alpn_select_cb(ctx->ssl_ctx, pq_alpn_select_cb, ctx);

    if (require_client_cert) {
        SSL_CTX_set_verify(
            ctx->ssl_ctx,
            SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT,
            pq_verify_peer_cb
        );
    } else {
        SSL_CTX_set_verify(ctx->ssl_ctx, SSL_VERIFY_NONE, NULL);
    }
    return ctx;

fail:
    pq_tls_release(ctx);
    return NULL;
}

void planck_quic_tls_free(void *tls_ctx) {
    pq_tls_release((pq_tls_ctx *)tls_ctx);
}
