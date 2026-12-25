/*
 * Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
 * Portions adapted from anomalyco/blood pkg/quic/quic_shim.c,
 * Copyright (c) 2026 Anomaly, licensed under the MIT License.
 *
 * Narrow C11 shim bridging Blood's `planck.quic_mtls` package to libngtcp2 +
 * libngtcp2_crypto_ossl + OpenSSL.
 *
 * Security & architecture notes:
 * - Zero bespoke cryptography: TLS 1.3 (RFC 9001), ECDSA P-256 identity X.509 v3 generation,
 *   mTLS client-certificate enforcement, SHA-256 fingerprint pinning, RFC 8446 §7.5 EKM export
 *   (`SSL_export_keying_material`), CSPRNG (`RAND_bytes`), and QUIC packet/header protection are
 *   delegated to OpenSSL and libngtcp2_crypto_ossl.
 * - QUIC v1 transport state machine (RFC 9000 / 9002) is delegated to libngtcp2.
 * - TX stream data uses fixed-address chunk nodes recycled through a per-connection freelist so
 *   pointers retained by ngtcp2 until `acked_stream_data_offset` never move or dangle.
 * - RX stream data uses fixed-size chunk queues bounded by QUIC flow control.
 */

#ifdef __linux__
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include <ngtcp2/ngtcp2.h>
#include <ngtcp2/ngtcp2_crypto.h>
#include <ngtcp2/ngtcp2_crypto_ossl.h>

#include <openssl/bio.h>
#include <openssl/bn.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

/* -------------------------------------------------------------------------- */
/* Flat C-ABI status/error codes shared with `ffi.blood`                      */
/* -------------------------------------------------------------------------- */

#define PQ_OK                     0
#define PQ_ERR_INVALID_ARG       -1
#define PQ_ERR_NOMEM             -2
#define PQ_ERR_TLS               -3
#define PQ_ERR_PROTO             -4
#define PQ_ERR_INVALID_STATE     -5
#define PQ_ERR_STREAM_NOT_FOUND  -6
#define PQ_ERR_STREAM_LIMIT      -7
#define PQ_ERR_STREAM_STATE      -8
#define PQ_ERR_FLOW_CONTROL      -9
#define PQ_ERR_WOULD_BLOCK       -10
#define PQ_ERR_CLOSING           -11
#define PQ_ERR_DRAINING          -12
#define PQ_ERR_IDLE_CLOSE        -13
#define PQ_ERR_HANDSHAKE_TIMEOUT -14
#define PQ_ERR_BUF_TOO_SMALL     -15
#define PQ_ERR_VERSION_NEG       -16
#define PQ_ERR_DROP_CONN         -17
#define PQ_ERR_INTERNAL          -18
#define PQ_ERR_DISCARD           -19
#define PQ_ERR_HOST_NOT_TRUSTED  -20
#define PQ_ERR_NO_PEER_CERT      -21

/* Event tags matching `ffi.blood` */
#define PQ_EV_HANDSHAKE_COMPLETED 1u
#define PQ_EV_STREAM_OPENED       2u
#define PQ_EV_STREAM_READABLE     3u
#define PQ_EV_STREAM_WRITABLE     4u
#define PQ_EV_STREAM_RESET        5u
#define PQ_EV_STREAM_STOP_SENDING 6u
#define PQ_EV_STREAM_CLOSED       7u
#define PQ_EV_CONNECTION_CLOSED   9u
#define PQ_EV_NEW_SCID            10u
#define PQ_EV_RETIRE_SCID         11u

#define PQ_SCID_LEN               16u
#define PQ_CHUNK_SMALL            4096u
#define PQ_CHUNK_MED              16384u
#define PQ_CHUNK_LARGE            65536u
#define PQ_MAX_FREE_SMALL         4u
#define PQ_MAX_FREE_MED           4u
#define PQ_MAX_FREE_LARGE         8u
#define PQ_MAX_CLOSED_TOMBSTONES  64u
#define PQ_MAX_EVENTS             65536u
#define PQ_MAX_TX_BUF_PER_STREAM  (8u * 1024u * 1024u)

/* -------------------------------------------------------------------------- */
/* Flat C-ABI data structs                                                    */
/* -------------------------------------------------------------------------- */

typedef struct {
    uint8_t ip[16];
    uint32_t scope_id;
    uint16_t port;
    uint8_t family; /* 4 = IPv4, 6 = IPv6 */
    uint8_t pad;
} pq_addr;

typedef struct {
    uint64_t max_idle_timeout_ns;
    uint64_t initial_max_data;
    uint64_t initial_max_stream_data_bidi_local;
    uint64_t initial_max_stream_data_bidi_remote;
    uint64_t initial_max_stream_data_uni;
    uint64_t initial_max_streams_bidi;
    uint64_t initial_max_streams_uni;
    uint64_t max_udp_payload_size;
    uint64_t keep_alive_ns;
    uint64_t handshake_timeout_ns;
    uint32_t cc_algo; /* 0 = Reno, 1 = Cubic, 2 = BBR */
    uint32_t grease_quic_bit;
} pq_transport_cfg;

typedef struct {
    uint32_t handshake_completed;
    uint32_t handshake_confirmed;
    uint32_t closing;
    uint32_t draining;
    uint32_t closed;
    uint32_t close_is_app;
    uint32_t has_close_err;
    uint32_t pad;
    uint64_t close_code;
    uint64_t close_frame_type;
    uint64_t streams_bidi_left;
    uint64_t streams_uni_left;
    uint64_t max_data_left;
} pq_conn_status;

typedef struct {
    uint64_t latest_rtt_ns;
    uint64_t min_rtt_ns;
    uint64_t smoothed_rtt_ns;
    uint64_t rttvar_ns;
    uint64_t cwnd;
    uint64_t bytes_in_flight;
    uint64_t pkt_sent;
    uint64_t bytes_sent;
    uint64_t pkt_recv;
    uint64_t bytes_recv;
    uint64_t pkt_lost;
    uint64_t bytes_lost;
} pq_conn_stats;

typedef struct {
    uint64_t max_idle_timeout_ns;
    uint64_t initial_max_data;
    uint64_t initial_max_stream_data_bidi_local;
    uint64_t initial_max_stream_data_bidi_remote;
    uint64_t initial_max_stream_data_uni;
    uint64_t initial_max_streams_bidi;
    uint64_t initial_max_streams_uni;
    uint64_t max_udp_payload_size;
    uint64_t active_connection_id_limit;
} pq_remote_params;

typedef struct {
    uint64_t readable_bytes;
    uint64_t tx_queued_bytes;
    uint64_t tx_writable_bytes;
    uint64_t peer_reset_code;
    uint64_t peer_stop_sending_code;
    uint32_t rx_fin;
    uint32_t tx_fin_queued;
    uint32_t tx_fin_sent;
    uint32_t peer_reset;
    uint32_t peer_stop_sending;
    uint32_t closed;
} pq_stream_state;

typedef struct {
    uint32_t kind;
    uint32_t extra;
    int64_t stream_id;
    uint64_t code;
} pq_event;

/* -------------------------------------------------------------------------- */
/* One-time OpenSSL / ngtcp2_crypto_ossl initialization                       */
/* -------------------------------------------------------------------------- */

static pthread_once_t g_pq_init_once = PTHREAD_ONCE_INIT;
static int g_pq_init_ok = 0;

static void pq_do_init(void) {
    if (ngtcp2_crypto_ossl_init() == 0) {
        g_pq_init_ok = 1;
    }
}

static int pq_ensure_init(void) {
    pthread_once(&g_pq_init_once, pq_do_init);
    return g_pq_init_ok ? 0 : -1;
}

static void pq_set_err(uint8_t *err_buf, size_t err_cap, size_t *err_len, const char *msg) {
    if (!err_len) return;
    if (!err_buf || err_cap == 0 || !msg) {
        *err_len = 0;
        return;
    }
    size_t n = strlen(msg);
    if (n > err_cap) n = err_cap;
    memcpy(err_buf, msg, n);
    *err_len = n;
}

static void pq_set_ossl_err(uint8_t *err_buf, size_t err_cap, size_t *err_len, const char *fallback) {
    unsigned long e = ERR_get_error();
    if (e != 0) {
        char buf[256];
        ERR_error_string_n(e, buf, sizeof(buf));
        pq_set_err(err_buf, err_cap, err_len, buf);
        while (ERR_get_error() != 0) {}
    } else {
        pq_set_err(err_buf, err_cap, err_len, fallback);
    }
}

static int pq_addr_to_sockaddr(const pq_addr *a, struct sockaddr_storage *ss, socklen_t *out_len) {
    memset(ss, 0, sizeof(*ss));
    if (a->family == 4) {
        struct sockaddr_in *s4 = (struct sockaddr_in *)ss;
        s4->sin_family = AF_INET;
        s4->sin_port = htons(a->port);
        memcpy(&s4->sin_addr, a->ip, 4);
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
        s4->sin_len = (uint8_t)sizeof(struct sockaddr_in);
#endif
        *out_len = (socklen_t)sizeof(struct sockaddr_in);
        return 0;
    } else if (a->family == 6) {
        struct sockaddr_in6 *s6 = (struct sockaddr_in6 *)ss;
        s6->sin6_family = AF_INET6;
        s6->sin6_port = htons(a->port);
        s6->sin6_scope_id = a->scope_id;
        memcpy(&s6->sin6_addr, a->ip, 16);
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
        s6->sin6_len = (uint8_t)sizeof(struct sockaddr_in6);
#endif
        *out_len = (socklen_t)sizeof(struct sockaddr_in6);
        return 0;
    }
    return -1;
}

static void pq_sockaddr_to_addr(const struct sockaddr *sa, socklen_t salen, pq_addr *out) {
    memset(out, 0, sizeof(*out));
    if (!sa || salen < (socklen_t)sizeof(struct sockaddr)) return;
    if (sa->sa_family == AF_INET && salen >= (socklen_t)sizeof(struct sockaddr_in)) {
        struct sockaddr_in s4;
        memcpy(&s4, sa, sizeof(s4));
        out->family = 4;
        out->port = ntohs(s4.sin_port);
        memcpy(out->ip, &s4.sin_addr, 4);
    } else if (sa->sa_family == AF_INET6 && salen >= (socklen_t)sizeof(struct sockaddr_in6)) {
        struct sockaddr_in6 s6;
        memcpy(&s6, sa, sizeof(s6));
        out->family = 6;
        out->port = ntohs(s6.sin6_port);
        out->scope_id = s6.sin6_scope_id;
        memcpy(out->ip, &s6.sin6_addr, 16);
    }
}

static void pq_copy_path_remote(const ngtcp2_path *path, pq_addr *out) {
    if (!out) return;
    if (path && path->remote.addr) {
        pq_sockaddr_to_addr(path->remote.addr, path->remote.addrlen, out);
    } else {
        memset(out, 0, sizeof(*out));
    }
}

static int32_t pq_map_ngtcp2_err(int rv) {
    if (rv >= 0) return PQ_OK;
    switch (rv) {
    case NGTCP2_ERR_INVALID_ARGUMENT: return PQ_ERR_INVALID_ARG;
    case NGTCP2_ERR_NOMEM: return PQ_ERR_NOMEM;
    case NGTCP2_ERR_CRYPTO: return PQ_ERR_TLS;
    case NGTCP2_ERR_INVALID_STATE: return PQ_ERR_INVALID_STATE;
    case NGTCP2_ERR_STREAM_NOT_FOUND: return PQ_ERR_STREAM_NOT_FOUND;
    case NGTCP2_ERR_STREAM_ID_BLOCKED:
    case NGTCP2_ERR_STREAM_LIMIT: return PQ_ERR_STREAM_LIMIT;
    case NGTCP2_ERR_STREAM_STATE:
    case NGTCP2_ERR_STREAM_SHUT_WR: return PQ_ERR_STREAM_STATE;
    case NGTCP2_ERR_STREAM_DATA_BLOCKED:
    case NGTCP2_ERR_FLOW_CONTROL: return PQ_ERR_FLOW_CONTROL;
    case NGTCP2_ERR_CLOSING: return PQ_ERR_CLOSING;
    case NGTCP2_ERR_DRAINING: return PQ_ERR_DRAINING;
    case NGTCP2_ERR_IDLE_CLOSE: return PQ_ERR_IDLE_CLOSE;
    case NGTCP2_ERR_HANDSHAKE_TIMEOUT: return PQ_ERR_HANDSHAKE_TIMEOUT;
    case NGTCP2_ERR_NOBUF: return PQ_ERR_BUF_TOO_SMALL;
    case NGTCP2_ERR_RECV_VERSION_NEGOTIATION:
    case NGTCP2_ERR_VERSION_NEGOTIATION:
    case NGTCP2_ERR_VERSION_NEGOTIATION_FAILURE: return PQ_ERR_VERSION_NEG;
    case NGTCP2_ERR_DROP_CONN: return PQ_ERR_DROP_CONN;
    case NGTCP2_ERR_DISCARD_PKT: return PQ_ERR_DISCARD;
    default: return PQ_ERR_PROTO;
    }
}

/* -------------------------------------------------------------------------- */
/* ECDSA P-256 self-signed X.509 v3 identity generation & PEM parsing         */
/* -------------------------------------------------------------------------- */

static int pq_bio_copy_out(BIO *bio, uint8_t *out, size_t out_cap, size_t *out_len) {
    char *data = NULL;
    long n = BIO_get_mem_data(bio, &data);
    if (n < 0 || !data) return PQ_ERR_INTERNAL;
    size_t un = (size_t)n;
    *out_len = un;
    if (un > out_cap) return PQ_ERR_BUF_TOO_SMALL;
    if (un > 0 && out) memcpy(out, data, un);
    return PQ_OK;
}

static int pq_add_x509_ext(X509 *cert, int nid, const char *value) {
    X509V3_CTX ctx;
    X509V3_set_ctx_nodb(&ctx);
    X509V3_set_ctx(&ctx, cert, cert, NULL, NULL, 0);
    X509_EXTENSION *ex = X509V3_EXT_conf_nid(NULL, &ctx, nid, value);
    if (!ex) return 0;
    int ok = X509_add_ext(cert, ex, -1);
    X509_EXTENSION_free(ex);
    return ok == 1;
}

int32_t planck_quic_identity_generate(
    const uint8_t *cn,
    size_t cn_len,
    uint8_t *cert_pem_out,
    size_t cert_pem_cap,
    size_t *cert_pem_len,
    uint8_t *key_pem_out,
    size_t key_pem_cap,
    size_t *key_pem_len,
    uint8_t *cert_der_out,
    size_t cert_der_cap,
    size_t *cert_der_len,
    uint8_t *fp32_out,
    uint8_t *err_buf,
    size_t err_cap,
    size_t *err_len
) {
    if (err_len) *err_len = 0;
    if (!cert_pem_len || !key_pem_len || !cert_der_len || !fp32_out ||
        (cn_len > 0 && !cn) || cn_len > (size_t)INT_MAX) {
        pq_set_err(err_buf, err_cap, err_len, "invalid identity_generate arguments");
        return PQ_ERR_INVALID_ARG;
    }
    *cert_pem_len = 0;
    *key_pem_len = 0;
    *cert_der_len = 0;

    int32_t rc = PQ_ERR_INTERNAL;
    EVP_PKEY *pkey = NULL;
    X509 *cert = NULL;
    BIGNUM *bn = NULL;
    ASN1_INTEGER *serial = NULL;
    BIO *cert_bio = NULL;
    BIO *key_bio = NULL;

    pkey = EVP_EC_gen("P-256");
    if (!pkey) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "EVP_EC_gen(P-256) failed");
        goto cleanup;
    }

    cert = X509_new();
    if (!cert) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "X509_new failed");
        rc = PQ_ERR_NOMEM;
        goto cleanup;
    }

    /* X.509 v3 (version value 2) */
    if (X509_set_version(cert, 2) != 1) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "X509_set_version failed");
        goto cleanup;
    }

    /* Positive 127-bit random serial matching Planck's Go NewIdentity */
    uint8_t serial_bytes[16];
    if (RAND_bytes(serial_bytes, (int)sizeof(serial_bytes)) != 1) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "RAND_bytes failed");
        goto cleanup;
    }
    serial_bytes[0] &= 0x7fu;
    int all_zero = 1;
    for (size_t i = 0; i < sizeof(serial_bytes); i++) {
        if (serial_bytes[i] != 0) {
            all_zero = 0;
            break;
        }
    }
    if (all_zero) serial_bytes[15] = 1u;

    bn = BN_bin2bn(serial_bytes, (int)sizeof(serial_bytes), NULL);
    if (!bn) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "BN_bin2bn failed");
        rc = PQ_ERR_NOMEM;
        goto cleanup;
    }
    serial = BN_to_ASN1_INTEGER(bn, NULL);
    if (!serial || X509_set_serialNumber(cert, serial) != 1) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "X509_set_serialNumber failed");
        goto cleanup;
    }

    /* Validity: now - 1h .. now + 20 years */
    if (!X509_gmtime_adj(X509_getm_notBefore(cert), -3600L) ||
        !X509_gmtime_adj(X509_getm_notAfter(cert), 20L * 365L * 86400L)) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "X509_gmtime_adj failed");
        goto cleanup;
    }

    if (X509_set_pubkey(cert, pkey) != 1) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "X509_set_pubkey failed");
        goto cleanup;
    }

    X509_NAME *subj = X509_get_subject_name(cert);
    if (!subj) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "X509_get_subject_name failed");
        goto cleanup;
    }
    if (cn_len > 0) {
        if (X509_NAME_add_entry_by_NID(subj, NID_commonName, MBSTRING_UTF8, cn, (int)cn_len, -1, 0) != 1) {
            pq_set_ossl_err(err_buf, err_cap, err_len, "X509_NAME_add_entry_by_NID failed");
            goto cleanup;
        }
    }
    if (X509_set_issuer_name(cert, subj) != 1) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "X509_set_issuer_name failed");
        goto cleanup;
    }

    /* KeyUsage: DigitalSignature (critical), ExtKeyUsage: ServerAuth + ClientAuth */
    if (!pq_add_x509_ext(cert, NID_key_usage, "critical,digitalSignature") ||
        !pq_add_x509_ext(cert, NID_ext_key_usage, "serverAuth,clientAuth")) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "failed to add X.509 extensions");
        goto cleanup;
    }

    if (X509_sign(cert, pkey, EVP_sha256()) <= 0) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "X509_sign failed");
        goto cleanup;
    }

    /* Export DER */
    int der_n = i2d_X509(cert, NULL);
    if (der_n <= 0) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "i2d_X509 length failed");
        goto cleanup;
    }
    *cert_der_len = (size_t)der_n;

    /* Export cert PEM and PKCS#8 private key PEM */
    cert_bio = BIO_new(BIO_s_mem());
    key_bio = BIO_new(BIO_s_mem());
    if (!cert_bio || !key_bio) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "BIO_new failed");
        rc = PQ_ERR_NOMEM;
        goto cleanup;
    }
    if (PEM_write_bio_X509(cert_bio, cert) != 1) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "PEM_write_bio_X509 failed");
        goto cleanup;
    }
    if (PEM_write_bio_PKCS8PrivateKey(key_bio, pkey, NULL, NULL, 0, NULL, NULL) != 1) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "PEM_write_bio_PKCS8PrivateKey failed");
        goto cleanup;
    }

    int32_t rc1 = pq_bio_copy_out(cert_bio, cert_pem_out, cert_pem_cap, cert_pem_len);
    int32_t rc2 = pq_bio_copy_out(key_bio, key_pem_out, key_pem_cap, key_pem_len);
    if (rc1 != PQ_OK || rc2 != PQ_OK || (size_t)der_n > cert_der_cap) {
        rc = PQ_ERR_BUF_TOO_SMALL;
        goto cleanup;
    }

    if (cert_der_out) {
        unsigned char *p = cert_der_out;
        if (i2d_X509(cert, &p) != der_n) {
            pq_set_ossl_err(err_buf, err_cap, err_len, "i2d_X509 write failed");
            goto cleanup;
        }
    }

    unsigned int fp_len = 0;
    if (X509_digest(cert, EVP_sha256(), fp32_out, &fp_len) != 1 || fp_len != 32u) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "X509_digest failed");
        goto cleanup;
    }

    rc = PQ_OK;

cleanup:
    if (key_bio) BIO_free(key_bio);
    if (cert_bio) BIO_free(cert_bio);
    if (serial) ASN1_INTEGER_free(serial);
    if (bn) BN_free(bn);
    if (cert) X509_free(cert);
    if (pkey) EVP_PKEY_free(pkey);
    return rc;
}

int32_t planck_quic_identity_parse_pem(
    const uint8_t *cert_pem,
    size_t cert_pem_len,
    const uint8_t *key_pem,
    size_t key_pem_len,
    uint8_t *cert_der_out,
    size_t cert_der_cap,
    size_t *cert_der_len,
    uint8_t *fp32_out,
    uint8_t *err_buf,
    size_t err_cap,
    size_t *err_len
) {
    if (err_len) *err_len = 0;
    if (!cert_pem || cert_pem_len == 0 || cert_pem_len > (size_t)INT_MAX ||
        !key_pem || key_pem_len == 0 || key_pem_len > (size_t)INT_MAX ||
        !cert_der_len || !fp32_out) {
        pq_set_err(err_buf, err_cap, err_len, "invalid identity_parse_pem arguments");
        return PQ_ERR_INVALID_ARG;
    }
    *cert_der_len = 0;

    int32_t rc = PQ_ERR_TLS;
    BIO *cbio = NULL;
    BIO *kbio = NULL;
    X509 *cert = NULL;
    EVP_PKEY *pkey = NULL;

    cbio = BIO_new_mem_buf(cert_pem, (int)cert_pem_len);
    kbio = BIO_new_mem_buf(key_pem, (int)key_pem_len);
    if (!cbio || !kbio) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "BIO_new_mem_buf failed");
        rc = PQ_ERR_NOMEM;
        goto cleanup;
    }

    cert = PEM_read_bio_X509(cbio, NULL, NULL, NULL);
    if (!cert) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "invalid certificate PEM");
        goto cleanup;
    }
    pkey = PEM_read_bio_PrivateKey(kbio, NULL, NULL, NULL);
    if (!pkey) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "invalid private key PEM");
        goto cleanup;
    }
    if (X509_check_private_key(cert, pkey) != 1) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "certificate and private key do not match");
        goto cleanup;
    }

    int der_n = i2d_X509(cert, NULL);
    if (der_n <= 0) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "i2d_X509 length failed");
        rc = PQ_ERR_INTERNAL;
        goto cleanup;
    }
    *cert_der_len = (size_t)der_n;
    if ((size_t)der_n > cert_der_cap) {
        rc = PQ_ERR_BUF_TOO_SMALL;
        goto cleanup;
    }
    if (cert_der_out) {
        unsigned char *p = cert_der_out;
        if (i2d_X509(cert, &p) != der_n) {
            pq_set_ossl_err(err_buf, err_cap, err_len, "i2d_X509 write failed");
            rc = PQ_ERR_INTERNAL;
            goto cleanup;
        }
    }

    unsigned int fp_len = 0;
    if (X509_digest(cert, EVP_sha256(), fp32_out, &fp_len) != 1 || fp_len != 32u) {
        pq_set_ossl_err(err_buf, err_cap, err_len, "X509_digest failed");
        rc = PQ_ERR_INTERNAL;
        goto cleanup;
    }

    rc = PQ_OK;

cleanup:
    if (pkey) EVP_PKEY_free(pkey);
    if (cert) X509_free(cert);
    if (kbio) BIO_free(kbio);
    if (cbio) BIO_free(cbio);
    return rc;
}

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

/* -------------------------------------------------------------------------- */
/* Events, stateless version negotiation, UDP socket tuning & batching        */
/* -------------------------------------------------------------------------- */

int32_t planck_quic_conn_next_event(void *ptr, pq_event *out) {
    pq_conn *c = (pq_conn *)ptr;
    if (!c || !out) return PQ_ERR_INVALID_ARG;
    if (c->ev_len == 0) {
        if (c->ev_cap > 256u) {
            pq_event *shrunk = (pq_event *)malloc(64u * sizeof(pq_event));
            if (shrunk) {
                free(c->events);
                c->events = shrunk;
                c->ev_cap = 64u;
                c->ev_head = 0;
            }
        }
        return 0;
    }
    *out = c->events[c->ev_head];
    c->ev_head = (c->ev_head + 1u) % c->ev_cap;
    c->ev_len--;
    if (c->ev_len == 0 && c->ev_cap > 256u) {
        pq_event *shrunk = (pq_event *)malloc(64u * sizeof(pq_event));
        if (shrunk) {
            free(c->events);
            c->events = shrunk;
            c->ev_cap = 64u;
            c->ev_head = 0;
        }
    }
    return 1;
}

int32_t planck_quic_write_version_neg(
    const uint8_t *dcid,
    size_t dcid_len,
    const uint8_t *scid,
    size_t scid_len,
    uint8_t *out,
    size_t out_cap,
    size_t *written_out
) {
    if (!out || !written_out || dcid_len > NGTCP2_MAX_CIDLEN || scid_len > NGTCP2_MAX_CIDLEN) {
        return PQ_ERR_INVALID_ARG;
    }
    *written_out = 0;
    uint8_t rand_byte = 0;
    if (RAND_bytes(&rand_byte, 1) != 1) {
        return PQ_ERR_INTERNAL;
    }
    const uint32_t sv[1] = { NGTCP2_PROTO_VER_V1 };
    ngtcp2_ssize n = ngtcp2_pkt_write_version_negotiation(
        out,
        out_cap,
        rand_byte,
        dcid,
        dcid_len,
        scid,
        scid_len,
        sv,
        1u
    );
    if (n < 0) return pq_map_ngtcp2_err((int)n);
    *written_out = (size_t)n;
    return PQ_OK;
}

int32_t planck_quic_tune_udp_fd(int32_t fd, uint32_t buf_bytes) {
    if (fd < 0) return PQ_ERR_INVALID_ARG;
    int sz = (buf_bytes > (uint32_t)INT_MAX) ? INT_MAX : (int)buf_bytes;
    while (sz >= 262144) {
        int r1 = setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &sz, (socklen_t)sizeof(sz));
        int r2 = setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sz, (socklen_t)sizeof(sz));
        if (r1 == 0 && r2 == 0) return PQ_OK;
        sz /= 2;
    }
    return PQ_OK;
}

#define PQ_UDP_BATCH_MAX 64u

#ifdef __APPLE__
struct pq_msghdr_x {
    void *msg_name;
    socklen_t msg_namelen;
    struct iovec *msg_iov;
    int msg_iovlen;
    void *msg_control;
    socklen_t msg_controllen;
    int msg_flags;
    size_t msg_datalen;
};
extern ssize_t sendmsg_x(int s, const struct pq_msghdr_x *msgp, unsigned int cnt, int flags);
extern ssize_t recvmsg_x(int s, struct pq_msghdr_x *msgp, unsigned int cnt, int flags);
#endif

int32_t planck_quic_udp_send_batch(
    int32_t fd,
    const pq_addr *remote,
    const uint8_t *buf,
    const uint32_t *lens,
    size_t count,
    size_t *sent_out
) {
    if (fd < 0 || !remote || !buf || !lens || !sent_out) return PQ_ERR_INVALID_ARG;
    *sent_out = 0;
    if (count == 0) return PQ_OK;
    if (count > PQ_UDP_BATCH_MAX) count = PQ_UDP_BATCH_MAX;

    struct sockaddr_storage ss;
    socklen_t slen = 0;
    void *msg_name = NULL;
    if (remote->family != 0) {
        if (pq_addr_to_sockaddr(remote, &ss, &slen) != 0) return PQ_ERR_INVALID_ARG;
        msg_name = &ss;
    }

#ifdef __APPLE__
    struct iovec iovs[PQ_UDP_BATCH_MAX];
    struct pq_msghdr_x hdrs[PQ_UDP_BATCH_MAX];
    size_t off = 0;
    for (size_t i = 0; i < count; i++) {
        iovs[i].iov_base = (void *)(buf + off);
        iovs[i].iov_len = lens[i];
        memset(&hdrs[i], 0, sizeof(hdrs[i]));
        hdrs[i].msg_name = msg_name;
        hdrs[i].msg_namelen = slen;
        hdrs[i].msg_iov = &iovs[i];
        hdrs[i].msg_iovlen = 1;
        off += lens[i];
    }
    ssize_t n = sendmsg_x(fd, hdrs, (unsigned int)count, 0);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS || errno == EINTR) {
            return PQ_OK;
        }
        return PQ_ERR_INTERNAL;
    }
    *sent_out = (size_t)n;
    return PQ_OK;
#elif defined(__linux__)
    struct iovec iovs[PQ_UDP_BATCH_MAX];
    struct mmsghdr hdrs[PQ_UDP_BATCH_MAX];
    size_t off = 0;
    for (size_t i = 0; i < count; i++) {
        iovs[i].iov_base = (void *)(buf + off);
        iovs[i].iov_len = lens[i];
        memset(&hdrs[i], 0, sizeof(hdrs[i]));
        hdrs[i].msg_hdr.msg_name = msg_name;
        hdrs[i].msg_hdr.msg_namelen = slen;
        hdrs[i].msg_hdr.msg_iov = &iovs[i];
        hdrs[i].msg_hdr.msg_iovlen = 1;
        off += lens[i];
    }
    int n = sendmmsg(fd, hdrs, (unsigned int)count, MSG_DONTWAIT);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS || errno == EINTR) {
            return PQ_OK;
        }
        return PQ_ERR_INTERNAL;
    }
    *sent_out = (size_t)n;
    return PQ_OK;
#else
    size_t off = 0;
    size_t sent = 0;
    for (size_t i = 0; i < count; i++) {
        ssize_t n = msg_name
            ? sendto(fd, buf + off, lens[i], 0, (const struct sockaddr *)msg_name, slen)
            : send(fd, buf + off, lens[i], 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS || errno == EINTR) {
                break;
            }
            return PQ_ERR_INTERNAL;
        }
        off += lens[i];
        sent++;
    }
    *sent_out = sent;
    return PQ_OK;
#endif
}

int32_t planck_quic_udp_recv_batch(
    int32_t fd,
    uint8_t *buf,
    size_t slot_stride,
    uint32_t *lens_out,
    pq_addr *addrs_out,
    size_t max_pkts,
    size_t *recv_out
) {
    if (fd < 0 || !buf || slot_stride == 0 || !lens_out || !addrs_out || !recv_out) {
        return PQ_ERR_INVALID_ARG;
    }
    *recv_out = 0;
    if (max_pkts == 0) return PQ_OK;
    if (max_pkts > PQ_UDP_BATCH_MAX) max_pkts = PQ_UDP_BATCH_MAX;

    struct sockaddr_storage addrs[PQ_UDP_BATCH_MAX];
    struct iovec iovs[PQ_UDP_BATCH_MAX];

#ifdef __APPLE__
    struct pq_msghdr_x hdrs[PQ_UDP_BATCH_MAX];
    for (size_t i = 0; i < max_pkts; i++) {
        iovs[i].iov_base = buf + i * slot_stride;
        iovs[i].iov_len = slot_stride;
        memset(&hdrs[i], 0, sizeof(hdrs[i]));
        hdrs[i].msg_name = &addrs[i];
        hdrs[i].msg_namelen = (socklen_t)sizeof(addrs[i]);
        hdrs[i].msg_iov = &iovs[i];
        hdrs[i].msg_iovlen = 1;
    }
    ssize_t n = recvmsg_x(fd, hdrs, (unsigned int)max_pkts, MSG_DONTWAIT);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return PQ_OK;
        return PQ_ERR_INTERNAL;
    }
    for (ssize_t i = 0; i < n; i++) {
        lens_out[i] = (uint32_t)hdrs[i].msg_datalen;
        pq_sockaddr_to_addr((const struct sockaddr *)&addrs[i], hdrs[i].msg_namelen, &addrs_out[i]);
    }
    *recv_out = (size_t)n;
    return PQ_OK;
#elif defined(__linux__)
    struct mmsghdr hdrs[PQ_UDP_BATCH_MAX];
    for (size_t i = 0; i < max_pkts; i++) {
        iovs[i].iov_base = buf + i * slot_stride;
        iovs[i].iov_len = slot_stride;
        memset(&hdrs[i], 0, sizeof(hdrs[i]));
        hdrs[i].msg_hdr.msg_name = &addrs[i];
        hdrs[i].msg_hdr.msg_namelen = (socklen_t)sizeof(addrs[i]);
        hdrs[i].msg_hdr.msg_iov = &iovs[i];
        hdrs[i].msg_hdr.msg_iovlen = 1;
    }
    int n = recvmmsg(fd, hdrs, (unsigned int)max_pkts, MSG_DONTWAIT, NULL);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return PQ_OK;
        return PQ_ERR_INTERNAL;
    }
    for (int i = 0; i < n; i++) {
        lens_out[i] = (uint32_t)hdrs[i].msg_len;
        pq_sockaddr_to_addr((const struct sockaddr *)&addrs[i], hdrs[i].msg_hdr.msg_namelen, &addrs_out[i]);
    }
    *recv_out = (size_t)n;
    return PQ_OK;
#else
    size_t got = 0;
    for (size_t i = 0; i < max_pkts; i++) {
        socklen_t alen = (socklen_t)sizeof(addrs[i]);
        ssize_t n = recvfrom(fd, buf + i * slot_stride, slot_stride, 0, (struct sockaddr *)&addrs[i], &alen);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break;
            return PQ_ERR_INTERNAL;
        }
        lens_out[got] = (uint32_t)n;
        pq_sockaddr_to_addr((const struct sockaddr *)&addrs[i], alen, &addrs_out[got]);
        got++;
    }
    *recv_out = got;
    return PQ_OK;
#endif
}

int32_t planck_quic_conn_recv_udp_batch(
    int32_t fd,
    void *ptr,
    const pq_addr *local,
    uint64_t now_ns,
    size_t max_pkts,
    size_t *read_out
) {
    pq_conn *c = (pq_conn *)ptr;
    if (fd < 0 || !c || !c->conn || !local || !read_out) return PQ_ERR_INVALID_ARG;
    *read_out = 0;
    if (pq_transport_error(c) != PQ_OK) return pq_transport_error(c);
    if (max_pkts == 0) return PQ_OK;
    if (max_pkts > PQ_UDP_BATCH_MAX) max_pkts = PQ_UDP_BATCH_MAX;

    if (!c->rx_slab || c->rx_slab_pkts < max_pkts) {
        uint8_t *ns = (uint8_t *)realloc(c->rx_slab, max_pkts * 2048u);
        if (!ns) return PQ_ERR_NOMEM;
        c->rx_slab = ns;
        c->rx_slab_pkts = max_pkts;
    }
    uint32_t lens[PQ_UDP_BATCH_MAX];
    pq_addr remotes[PQ_UDP_BATCH_MAX];
    size_t got = 0;
    int32_t rrv = planck_quic_udp_recv_batch(fd, c->rx_slab, 2048u, lens, remotes, max_pkts, &got);
    if (rrv != PQ_OK) return rrv;
    if (got == 0) return PQ_OK;

    struct sockaddr_storage lss;
    socklen_t llen = 0;
    if (pq_addr_to_sockaddr(local, &lss, &llen) != 0) return PQ_ERR_INVALID_ARG;

    struct sockaddr_storage rss;
    socklen_t rlen = 0;
    int has_rss = 0;
    pq_addr last_remote;
    memset(&last_remote, 0, sizeof(last_remote));

    ngtcp2_pkt_info pi;
    memset(&pi, 0, sizeof(pi));
    for (size_t i = 0; i < got; i++) {
        if (lens[i] == 0) continue;
        if (!has_rss || memcmp(&last_remote, &remotes[i], sizeof(pq_addr)) != 0) {
            if (pq_addr_to_sockaddr(&remotes[i], &rss, &rlen) != 0) continue;
            last_remote = remotes[i];
            has_rss = 1;
        }
        ngtcp2_path path;
        path.local.addr = (struct sockaddr *)&lss;
        path.local.addrlen = llen;
        path.remote.addr = (struct sockaddr *)&rss;
        path.remote.addrlen = rlen;
        path.user_data = NULL;
        int rv = ngtcp2_conn_read_pkt(c->conn, &path, &pi, c->rx_slab + i * 2048u, lens[i], now_ns);
        if (pq_transport_error(c) != PQ_OK) return pq_transport_error(c);
        if (rv == 0) {
            (*read_out)++;
        } else if (rv == NGTCP2_ERR_DISCARD_PKT) {
            continue;
        } else {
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
    }
    if (*read_out > 0 && c->blocked_head && ngtcp2_conn_get_max_data_left2(c->conn) > 0) {
        pq_wake_blocked_streams(c);
    }
    return PQ_OK;
}
