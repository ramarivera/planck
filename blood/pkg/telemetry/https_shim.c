// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
//
// One HTTP request at a time on a thread of its own. Name lookups can't be
// interrupted, so whoever asked may walk away and leave the thread to finish
// alone. TLS is OpenSSL, the one the QUIC transport links. Who to trust is the
// system's answer: its own verifier on macOS and Windows, its CA files on Linux,
// where Go looks for them (crypto/x509/root_linux.go).
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>
#undef X509_NAME
#undef X509_EXTENSIONS
#undef PKCS7_SIGNER_INFO
#undef OCSP_REQUEST
#undef OCSP_RESPONSE
typedef SOCKET sock_t;
#define NO_SOCK INVALID_SOCKET
#define close_sock closesocket
#define poll WSAPoll
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
typedef int sock_t;
#define NO_SOCK (-1)
#define close_sock close
#endif
#ifdef __APPLE__
#include <Security/Security.h>
#endif

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

// The answers of planck_https_poll. Above 0 is the HTTP status.
enum { HTTPS_RUNNING = 0, HTTPS_LOOKUP = -1, HTTPS_CONNECT = -2, HTTPS_ROOTS = -3, HTTPS_TLS = -4, HTTPS_IO = -5, HTTPS_TIMEOUT = -6 };

typedef struct {
    atomic_int refs, result;
    atomic_bool cancelled;
    bool tls;
    char *host, *port, *root;
    unsigned char *request;
    size_t request_len;
    uint64_t deadline;
} Request;

static uint64_t now_ms(void) {
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
#endif
}

static void drop(Request *r) {
    if (atomic_fetch_sub(&r->refs, 1) != 1) return;
    free(r->host);
    free(r->port);
    free(r->root);
    free(r->request);
    free(r);
}

static bool over(const Request *r) { return atomic_load(&r->cancelled) || now_ms() >= r->deadline; }

// Waits for the socket in short steps, so that a cancellation is noticed.
static bool wait_sock(const Request *r, sock_t s, short events) {
    while (!over(r)) {
        struct pollfd p = {.fd = s, .events = events};
        int n = poll(&p, 1, 50);
        if (n > 0) return true;
#ifndef _WIN32
        if (n < 0 && errno != EINTR) return false;
#else
        if (n < 0) return false;
#endif
    }
    return false;
}

static bool would_block(void) {
#ifdef _WIN32
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
#else
    return errno == EINPROGRESS || errno == EAGAIN || errno == EWOULDBLOCK;
#endif
}

static sock_t dial(const Request *r, const struct addrinfo *a) {
    sock_t s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (s == NO_SOCK) return NO_SOCK;
#ifdef _WIN32
    u_long on = 1;
    bool ok = ioctlsocket(s, FIONBIO, &on) == 0;
#else
    bool ok = fcntl(s, F_SETFL, O_NONBLOCK) == 0 && fcntl(s, F_SETFD, FD_CLOEXEC) == 0;
#ifdef SO_NOSIGPIPE
    int on = 1;
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
#endif
    if (ok && connect(s, a->ai_addr, (socklen_t)a->ai_addrlen) != 0) {
        int err = 0;
        socklen_t len = sizeof err;
        ok = would_block() && wait_sock(r, s, POLLOUT) &&
             getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &len) == 0 && err == 0;
    }
    if (ok) return s;
    close_sock(s);
    return NO_SOCK;
}

#if defined(__APPLE__) || defined(_WIN32)
static X509 *only_root(const char *pem) {
    BIO *b = BIO_new_mem_buf(pem, -1);
    X509 *x = b ? PEM_read_bio_X509(b, NULL, NULL, NULL) : NULL;
    BIO_free(b);
    return x;
}
#endif

#ifdef __APPLE__
static SecCertificateRef sec_cert(X509 *x) {
    unsigned char *der = NULL;
    int len = i2d_X509(x, &der);
    if (len <= 0) return NULL;
    CFDataRef d = CFDataCreate(NULL, der, len);
    OPENSSL_free(der);
    if (!d) return NULL;
    SecCertificateRef c = SecCertificateCreateWithData(NULL, d);
    CFRelease(d);
    return c;
}

static int verify_chain(X509_STORE_CTX *ctx, void *arg) {
    const Request *r = arg;
    CFMutableArrayRef chain = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    STACK_OF(X509) *sent = X509_STORE_CTX_get0_untrusted(ctx);
    X509 *leaf = X509_STORE_CTX_get0_cert(ctx);
    bool ok = chain && leaf;
    for (int i = -1; ok && i < sk_X509_num(sent); i++) {
        X509 *x = i < 0 ? leaf : sk_X509_value(sent, i);
        if (i >= 0 && x == leaf) continue;
        SecCertificateRef c = sec_cert(x);
        ok = c != NULL;
        if (c) { CFArrayAppendValue(chain, c); CFRelease(c); }
    }
    CFStringRef name = CFStringCreateWithCString(NULL, r->host, kCFStringEncodingUTF8);
    SecPolicyRef policy = name ? SecPolicyCreateSSL(true, name) : NULL;
    SecTrustRef trust = NULL;
    ok = ok && policy && SecTrustCreateWithCertificates(chain, policy, &trust) == errSecSuccess;
    if (ok && r->root) {
        X509 *x = only_root(r->root);
        SecCertificateRef c = x ? sec_cert(x) : NULL;
        CFArrayRef roots = c ? CFArrayCreate(NULL, (const void **)&c, 1, &kCFTypeArrayCallBacks) : NULL;
        ok = roots && SecTrustSetAnchorCertificates(trust, roots) == errSecSuccess;
        if (roots) CFRelease(roots);
        if (c) CFRelease(c);
        X509_free(x);
    }
    ok = ok && SecTrustEvaluateWithError(trust, NULL);
    if (trust) CFRelease(trust);
    if (policy) CFRelease(policy);
    if (name) CFRelease(name);
    if (chain) CFRelease(chain);
    X509_STORE_CTX_set_error(ctx, ok ? X509_V_OK : X509_V_ERR_CERT_UNTRUSTED);
    return ok;
}
#endif

#ifdef _WIN32
static PCCERT_CONTEXT add_cert(HCERTSTORE store, X509 *x) {
    unsigned char *der = NULL;
    int len = i2d_X509(x, &der);
    if (len <= 0) return NULL;
    PCCERT_CONTEXT out = NULL;
    if (!CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING, der, (DWORD)len, CERT_STORE_ADD_ALWAYS, &out)) out = NULL;
    OPENSSL_free(der);
    return out;
}

static int verify_chain(X509_STORE_CTX *ctx, void *arg) {
    const Request *r = arg;
    HCERTSTORE sent = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL), roots = NULL;
    HCERTCHAINENGINE engine = NULL;
    PCCERT_CONTEXT leaf = sent ? add_cert(sent, X509_STORE_CTX_get0_cert(ctx)) : NULL;
    STACK_OF(X509) *more = X509_STORE_CTX_get0_untrusted(ctx);
    bool ok = leaf != NULL;
    for (int i = 0; ok && i < sk_X509_num(more); i++) {
        PCCERT_CONTEXT c = add_cert(sent, sk_X509_value(more, i));
        ok = c != NULL;
        if (c) CertFreeCertificateContext(c);
    }
    if (ok && r->root) {
        X509 *x = only_root(r->root);
        roots = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
        PCCERT_CONTEXT c = x && roots ? add_cert(roots, x) : NULL;
        CERT_CHAIN_ENGINE_CONFIG conf = {.cbSize = sizeof conf, .hExclusiveRoot = roots};
        ok = c && CertCreateCertificateChainEngine(&conf, &engine);
        if (c) CertFreeCertificateContext(c);
        X509_free(x);
    }
    LPSTR usage[] = {(LPSTR)szOID_PKIX_KP_SERVER_AUTH};
    CERT_CHAIN_PARA para = {.cbSize = sizeof para};
    para.RequestedUsage.dwType = USAGE_MATCH_TYPE_OR;
    para.RequestedUsage.Usage.cUsageIdentifier = 1;
    para.RequestedUsage.Usage.rgpszUsageIdentifier = usage;
    PCCERT_CHAIN_CONTEXT chain = NULL;
    ok = ok && CertGetCertificateChain(engine, leaf, NULL, sent, &para, 0, NULL, &chain);
    wchar_t name[256];
    ok = ok && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, r->host, -1, name, 256) > 0;
    if (ok) {
        SSL_EXTRA_CERT_CHAIN_POLICY_PARA ssl = {.cbSize = sizeof ssl};
        ssl.dwAuthType = AUTHTYPE_SERVER;
        ssl.pwszServerName = name;
        CERT_CHAIN_POLICY_PARA want = {.cbSize = sizeof want, .pvExtraPolicyPara = &ssl};
        CERT_CHAIN_POLICY_STATUS status = {.cbSize = sizeof status};
        ok = CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chain, &want, &status) && status.dwError == 0;
    }
    if (chain) CertFreeCertificateChain(chain);
    if (engine) CertFreeCertificateChainEngine(engine);
    if (leaf) CertFreeCertificateContext(leaf);
    if (roots) CertCloseStore(roots, 0);
    if (sent) CertCloseStore(sent, 0);
    X509_STORE_CTX_set_error(ctx, ok ? X509_V_OK : X509_V_ERR_CERT_UNTRUSTED);
    return ok;
}
#endif

static bool trust_system(SSL_CTX *ctx, Request *r) {
#if defined(__APPLE__) || defined(_WIN32)
    SSL_CTX_set_cert_verify_callback(ctx, verify_chain, r);
    return true;
#else
    X509_STORE *store = SSL_CTX_get_cert_store(ctx);
    if (r->root) {
        BIO *b = BIO_new_mem_buf(r->root, -1);
        X509 *x = b ? PEM_read_bio_X509(b, NULL, NULL, NULL) : NULL;
        bool ok = x && X509_STORE_add_cert(store, x) == 1;
        X509_free(x);
        BIO_free(b);
        return ok;
    }
    static const char *const files[] = {
        "/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt", "/etc/ssl/ca-bundle.pem",
        "/etc/pki/tls/cacert.pem", "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem", "/etc/ssl/cert.pem",
    };
    static const char *const dirs[] = {"/etc/ssl/certs", "/etc/pki/tls/certs"};
    const char *file = getenv("SSL_CERT_FILE"), *dir = getenv("SSL_CERT_DIR");
    bool any = false;
    if (file && *file) {
        any = X509_STORE_load_file(store, file) == 1;
    } else {
        for (size_t i = 0; !any && i < sizeof files / sizeof *files; i++) any = X509_STORE_load_file(store, files[i]) == 1;
    }
    if (dir && *dir) {
        any = X509_STORE_load_path(store, dir) == 1 || any;
    } else {
        for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
            if (access(dirs[i], R_OK | X_OK) == 0) any = X509_STORE_load_path(store, dirs[i]) == 1 || any;
        }
    }
    ERR_clear_error();
    return any;
#endif
}

static bool is_address(const char *host) {
    struct in6_addr a;
    return inet_pton(AF_INET, host, &a) == 1 || inet_pton(AF_INET6, host, &a) == 1;
}

// OpenSSL writes to the socket by itself. A peer that left must not raise SIGPIPE.
static int sock_write(BIO *b, const char *p, int n) {
    sock_t s = (sock_t)(intptr_t)BIO_get_data(b);
    BIO_clear_retry_flags(b);
#ifdef MSG_NOSIGNAL
    int got = (int)send(s, p, (size_t)n, MSG_NOSIGNAL);
#else
    int got = (int)send(s, p, n, 0);
#endif
    if (got < 0 && would_block()) BIO_set_retry_write(b);
    return got;
}

static int sock_read(BIO *b, char *p, int n) {
    sock_t s = (sock_t)(intptr_t)BIO_get_data(b);
    BIO_clear_retry_flags(b);
    int got = (int)recv(s, p, n, 0);
    if (got < 0 && would_block()) BIO_set_retry_read(b);
    return got;
}

static long sock_ctrl(BIO *b, int cmd, long num, void *ptr) {
    (void)b; (void)num; (void)ptr;
    return cmd == BIO_CTRL_FLUSH;
}

// The status of "HTTP/1.1 200 OK", or 0 before the line is complete.
static int status_of(const char *p, size_t n) {
    if (!memchr(p, '\n', n)) return n < 1024 ? 0 : HTTPS_IO;
    int major = 0, minor = 0, code = 0;
    if (sscanf(p, "HTTP/%d.%d %3d", &major, &minor, &code) != 3 || code < 100) return HTTPS_IO;
    return code;
}

typedef struct { sock_t s; SSL *ssl; } Link;

// The bytes moved, or 0 when the other side ended or failed.
static int transfer(const Request *r, Link *l, bool out, char *p, size_t n) {
    for (;;) {
        short want = out ? POLLOUT : POLLIN;
        int got = -1;
        if (l->ssl) {
            ERR_clear_error();
            got = out ? SSL_write(l->ssl, p, (int)n) : SSL_read(l->ssl, p, (int)n);
            if (got > 0) return got;
            int e = SSL_get_error(l->ssl, got);
            if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) return 0;
            want = e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT;
        } else {
#ifdef MSG_NOSIGNAL
            got = out ? (int)send(l->s, p, n, MSG_NOSIGNAL) : (int)recv(l->s, p, n, 0);
#else
            got = out ? (int)send(l->s, p, (int)n, 0) : (int)recv(l->s, p, (int)n, 0);
#endif
            if (got > 0) return got;
            if (got == 0 || !would_block()) return 0;
        }
        if (!wait_sock(r, l->s, want)) return 0;
    }
}

static int exchange(const Request *r, Link *l) {
    for (size_t at = 0; at < r->request_len;) {
        size_t n = r->request_len - at < 16384 ? r->request_len - at : 16384;
        int got = transfer(r, l, true, (char *)r->request + at, n);
        if (got <= 0) return HTTPS_IO;
        at += (size_t)got;
    }
    char head[1025];
    size_t n = 0;
    for (;;) {
        int got = transfer(r, l, false, head + n, sizeof head - 1 - n);
        if (got <= 0) return HTTPS_IO;
        n += (size_t)got;
        head[n] = 0;
        int code = status_of(head, n);
        if (code != 0) return code;
    }
}

static int speak_tls(Request *r, sock_t s) {
    static _Atomic(BIO_METHOD *) shared;
    BIO_METHOD *m = atomic_load(&shared);
    if (!m) {
        m = BIO_meth_new(BIO_get_new_index() | BIO_TYPE_SOURCE_SINK, "planck telemetry");
        if (!m || !BIO_meth_set_write(m, sock_write) || !BIO_meth_set_read(m, sock_read) || !BIO_meth_set_ctrl(m, sock_ctrl)) return HTTPS_TLS;
        BIO_METHOD *none = NULL;
        if (!atomic_compare_exchange_strong(&shared, &none, m)) { BIO_meth_free(m); m = none; }
    }
    int result = HTTPS_TLS;
    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) return HTTPS_TLS;
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
    if (!trust_system(ctx, r)) {
        SSL_CTX_free(ctx);
        return HTTPS_ROOTS;
    }
    SSL *ssl = SSL_new(ctx);
    BIO *b = ssl ? BIO_new(m) : NULL;
    if (b) {
        BIO_set_data(b, (void *)(intptr_t)s);
        BIO_set_init(b, 1);
        SSL_set_bio(ssl, b, b);
        static const unsigned char alpn[] = "\x08http/1.1";
        SSL_set_alpn_protos(ssl, alpn, sizeof alpn - 1);
        // The name is checked whatever the certificate chains to. On macOS and
        // Windows verify_chain checks it.
        bool named = is_address(r->host) ? X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), r->host) == 1
                                         : X509_VERIFY_PARAM_set1_host(SSL_get0_param(ssl), r->host, 0) == 1 && SSL_set_tlsext_host_name(ssl, r->host) == 1;
        Link l = {s, ssl};
        for (int up = named ? 0 : 1; up == 0;) {
            ERR_clear_error();
            int got = SSL_connect(ssl);
            if (got == 1) { result = SSL_get_verify_result(ssl) == X509_V_OK ? exchange(r, &l) : HTTPS_TLS; break; }
            int e = SSL_get_error(ssl, got);
            if ((e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) || !wait_sock(r, s, e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT)) break;
        }
        if (result > 0) SSL_shutdown(ssl);
    }
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    ERR_clear_error();
    return result;
}

static int serve(Request *r) {
    struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM}, *found = NULL;
    if (getaddrinfo(r->host, r->port, &hints, &found) != 0) return HTTPS_LOOKUP;
    sock_t s = NO_SOCK;
    uint64_t end = r->deadline;
    for (struct addrinfo *a = found; a && s == NO_SOCK && !over(r); a = a->ai_next) {
        // An address that swallows packets must leave time for the next.
        if (a->ai_next) r->deadline = now_ms() + (end - now_ms()) / 3;
        s = dial(r, a);
        r->deadline = end;
    }
    freeaddrinfo(found);
    if (s == NO_SOCK) return HTTPS_CONNECT;
    Link plain = {s, NULL};
    int result = r->tls ? speak_tls(r, s) : exchange(r, &plain);
    close_sock(s);
    return result;
}

#ifdef _WIN32
static DWORD WINAPI run(void *arg) {
    WSADATA wsa;
    bool up = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
#else
static void *run(void *arg) {
    bool up = true;
#endif
    Request *r = arg;
    int result = up ? serve(r) : HTTPS_CONNECT;
    if (result < 0 && over(r)) result = HTTPS_TIMEOUT;
    atomic_store(&r->result, result);
    drop(r);
#ifdef _WIN32
    if (up) WSACleanup();
#endif
    return 0;
}

static char *copy_text(const uint8_t *p, size_t n) {
    char *out = malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, p, n);
    out[n] = 0;
    return out;
}

// Starts a request. `root`, if not empty, is the only certificate trusted, for
// tests. Returns 0 when it could not start.
uint64_t planck_https_start(
    const uint8_t *host, size_t host_len, uint16_t port, int32_t tls, const uint8_t *root, size_t root_len,
    const uint8_t *request, size_t request_len, uint64_t timeout_ms) {
    Request *r = calloc(1, sizeof *r);
    if (!r) return 0;
    atomic_init(&r->refs, 2);
    atomic_init(&r->result, HTTPS_RUNNING);
    atomic_init(&r->cancelled, false);
    r->tls = tls != 0;
    r->host = copy_text(host, host_len);
    r->port = malloc(8);
    r->root = root_len ? copy_text(root, root_len) : NULL;
    r->request = (unsigned char *)copy_text(request, request_len);
    r->request_len = request_len;
    r->deadline = now_ms() + timeout_ms;
    bool ok = r->host && r->port && r->request && (!root_len || r->root);
    if (ok) {
        snprintf(r->port, 8, "%u", (unsigned)port);
#ifdef _WIN32
        HANDLE t = CreateThread(NULL, 0, run, r, 0, NULL);
        ok = t != NULL;
        if (t) CloseHandle(t);
#else
        pthread_attr_t attr;
        pthread_t t;
        ok = pthread_attr_init(&attr) == 0;
        if (ok) {
            pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
            ok = pthread_create(&t, &attr, run, r) == 0;
            pthread_attr_destroy(&attr);
        }
#endif
    }
    if (ok) return (uint64_t)(uintptr_t)r;
    drop(r);
    drop(r);
    return 0;
}

// 0 while it runs, the HTTP status, or what went wrong.
int32_t planck_https_poll(uint64_t h) { return h ? atomic_load(&((Request *)(uintptr_t)h)->result) : HTTPS_CONNECT; }

// Lets go of the request, and stops it if it still runs.
void planck_https_close(uint64_t h) {
    Request *r = (Request *)(uintptr_t)h;
    if (!r) return;
    atomic_store(&r->cancelled, true);
    drop(r);
}
