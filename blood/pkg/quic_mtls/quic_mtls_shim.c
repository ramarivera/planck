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

#include <errno.h>
#include <limits.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NGTCP2_STATICLIB
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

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

static CRYPTO_ONCE g_pq_init_once = CRYPTO_ONCE_STATIC_INIT;
static int g_pq_init_ok = 0;

static void pq_do_init(void) {
    if (ngtcp2_crypto_ossl_init() == 0) {
        g_pq_init_ok = 1;
    }
}

static int pq_ensure_init(void) {
    if (!CRYPTO_THREAD_run_once(&g_pq_init_once, pq_do_init)) return -1;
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

#include "quic_tls.h"
#include "quic_callbacks.h"
#include "quic_connection.h"
#include "quic_packets.h"
#include "quic_streams.h"
#include "quic_udp.h"
