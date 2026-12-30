// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
//
// planck.telemetry's HTTPS sender against servers of its own on loopback, with
// certificates made here. It talks to nothing else. From the repository:
//
//   Linux    clang -std=c11 blood/tests/https_sender_test.c -lssl -lcrypto -lpthread -o https-test
//   macOS    clang -std=c11 -I/opt/homebrew/include/planck-openssl blood/tests/https_sender_test.c \
//              -L/opt/homebrew/lib/planck-openssl -lssl.4 -lcrypto.4 -framework Security -framework CoreFoundation -o https-test
//   Windows  clang -std=c11 blood/tests/https_sender_test.c -llibssl -llibcrypto -lws2_32 -lcrypt32 -o https-test.exe
#include "../pkg/telemetry/https_shim.c"

#include <openssl/evp.h>
#include <openssl/x509.h>

static int failures;

static void check(bool ok, const char *what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

static void pause_ms(int ms) {
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    poll(NULL, 0, ms);
#endif
}

static void add_ext(X509 *x, X509 *issuer, int nid, const char *value) {
    X509V3_CTX c;
    X509V3_set_ctx(&c, issuer, x, NULL, NULL, 0);
    X509_EXTENSION *e = X509V3_EXT_conf_nid(NULL, &c, nid, value);
    if (!e || !X509_add_ext(x, e, -1)) abort();
    X509_EXTENSION_free(e);
}

typedef struct { X509 *cert; EVP_PKEY *key; } Cert;

// Valid from `from` to `to` days from now. Signed by `ca`, or by itself.
static Cert make_cert(const char *name, const char *san, const char *usage, const Cert *ca, int from, int to) {
    static long serial = 1000;
    Cert c = {X509_new(), EVP_EC_gen("P-256")};
    if (!c.cert || !c.key) abort();
    X509_set_version(c.cert, X509_VERSION_3);
    ASN1_INTEGER_set(X509_get_serialNumber(c.cert), ++serial);
    X509_gmtime_adj(X509_getm_notBefore(c.cert), (long)from * 86400);
    X509_gmtime_adj(X509_getm_notAfter(c.cert), (long)to * 86400);
    X509_set_pubkey(c.cert, c.key);
    X509_NAME *n = X509_NAME_new();
    X509_NAME_add_entry_by_txt(n, "CN", MBSTRING_UTF8, (const unsigned char *)name, -1, -1, 0);
    X509_set_subject_name(c.cert, n);
    X509_set_issuer_name(c.cert, ca ? X509_get_subject_name(ca->cert) : n);
    X509_NAME_free(n);
    X509 *issuer = ca ? ca->cert : c.cert;
    add_ext(c.cert, issuer, NID_basic_constraints, san ? "critical,CA:FALSE" : "critical,CA:TRUE");
    add_ext(c.cert, issuer, NID_key_usage, san ? "critical,digitalSignature" : "critical,keyCertSign,cRLSign");
    add_ext(c.cert, issuer, NID_subject_key_identifier, "hash");
    if (ca) add_ext(c.cert, issuer, NID_authority_key_identifier, "keyid:always");
    if (san) add_ext(c.cert, issuer, NID_subject_alt_name, san);
    if (usage) add_ext(c.cert, issuer, NID_ext_key_usage, usage);
    if (!X509_sign(c.cert, ca ? ca->key : c.key, EVP_sha256())) abort();
    return c;
}

static char *pem_of(X509 *x) {
    BIO *b = BIO_new(BIO_s_mem());
    PEM_write_bio_X509(b, x);
    char *p = NULL;
    long n = BIO_get_mem_data(b, &p);
    char *out = calloc(1, (size_t)n + 1);
    memcpy(out, p, (size_t)n);
    BIO_free(b);
    return out;
}

typedef struct {
    sock_t listener;
    uint16_t port;
    SSL_CTX *ctx;
    const char *reply; // NULL never answers
    char got[4096];
    atomic_int handshakes, done;
} Server;

static void serve_one(Server *v) {
    sock_t s = accept(v->listener, NULL, NULL);
    if (s == NO_SOCK) return;
    SSL *ssl = v->ctx ? SSL_new(v->ctx) : NULL;
    bool up = !ssl || (SSL_set_fd(ssl, (int)s) == 1 && SSL_accept(ssl) == 1);
    if (up) atomic_fetch_add(&v->handshakes, 1);
    size_t n = 0;
    while (up && n < sizeof v->got - 1 && !strstr(v->got, "\r\n\r\n[]")) {
        int got = ssl ? SSL_read(ssl, v->got + n, (int)(sizeof v->got - 1 - n)) : (int)recv(s, v->got + n, (int)(sizeof v->got - 1 - n), 0);
        if (got <= 0) break;
        n += (size_t)got;
    }
    if (up && v->reply) {
        if (ssl) SSL_write(ssl, v->reply, (int)strlen(v->reply));
        else send(s, v->reply, (int)strlen(v->reply), 0);
    }
    char end;
    if (up) while ((ssl ? SSL_read(ssl, &end, 1) : (int)recv(s, &end, 1, 0)) > 0) {}
    SSL_free(ssl);
    ERR_clear_error();
    close_sock(s);
}

#ifdef _WIN32
static DWORD WINAPI server_run(void *p)
#else
static void *server_run(void *p)
#endif
{
    Server *v = p;
    serve_one(v);
    atomic_store(&v->done, 1);
    return 0;
}

static Server *start_server(const Cert *c, const char *reply) {
    Server *v = calloc(1, sizeof *v);
    v->reply = reply;
    if (c) {
        v->ctx = SSL_CTX_new(TLS_server_method());
        if (SSL_CTX_use_certificate(v->ctx, c->cert) != 1 || SSL_CTX_use_PrivateKey(v->ctx, c->key) != 1) abort();
    }
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof a;
    v->listener = socket(AF_INET, SOCK_STREAM, 0);
    if (v->listener == NO_SOCK || bind(v->listener, (struct sockaddr *)&a, len) || listen(v->listener, 4) ||
        getsockname(v->listener, (struct sockaddr *)&a, &len)) abort();
    v->port = ntohs(a.sin_port);
#ifdef _WIN32
    CloseHandle(CreateThread(NULL, 0, server_run, v, 0, NULL));
#else
    pthread_t t;
    pthread_create(&t, NULL, server_run, v);
    pthread_detach(t);
#endif
    return v;
}

static const char REQUEST[] = "POST /v2/ HTTP/1.1\r\nHost: test\r\nContent-Length: 2\r\n\r\n[]";

static uint64_t begin(const char *host, uint16_t port, bool tls, const char *root, int timeout_ms) {
    return planck_https_start((const uint8_t *)host, strlen(host), port, tls, (const uint8_t *)root, root ? strlen(root) : 0,
                              (const uint8_t *)REQUEST, sizeof REQUEST - 1, (uint64_t)timeout_ms);
}

static int finish(uint64_t h) {
    int r = 0;
    while (!(r = planck_https_poll(h))) pause_ms(2);
    planck_https_close(h);
    return r;
}

// The answer of one server with certificate `c`, called `host`, when only `root` is trusted.
static int ask(const Cert *c, const char *host, const char *root, const char *reply, Server **out) {
    Server *v = start_server(c, reply);
    int r = finish(begin(host, v->port, c != NULL, root, 5000));
    if (out) *out = v;
    return r;
}

int main(void) {
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    setvbuf(stdout, NULL, _IONBF, 0);
    static const char OK[] = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
    Cert ca = make_cert("Planck Test Root", NULL, NULL, NULL, -1, 30);
    Cert other = make_cert("Another Root", NULL, NULL, NULL, -1, 30);
    Cert good = make_cert("localhost", "DNS:localhost,IP:127.0.0.1", "serverAuth", &ca, -1, 30);
    char *root = pem_of(ca.cert), *wrong = pem_of(other.cert);
    Server *v = NULL;

    check(ask(&good, "localhost", root, OK, &v) == 200, "a server whose certificate and name are right takes the request");
    check(strcmp(v->got, REQUEST) == 0, "it arrives whole");
    check(ask(&good, "127.0.0.1", root, OK, NULL) == 200, "a certificate for the address itself is fine");
    check(ask(&good, "localhost", root, "HTTP/1.1 503 Busy\r\n\r\n", NULL) == 503, "the server's refusal is passed on");
    check(ask(&good, "localhost", root, "HTTP/1.1 204 No Content\r\n\r\n", NULL) == 204, "an answer without a body is enough");
    check(ask(&good, "localhost", root, "nonsense\r\n", NULL) == HTTPS_IO, "an answer that is not HTTP is no answer");

    // Nothing of the request may reach any of these.
    struct { const char *what; Cert c; const char *root; } bad[] = {
        {"a root this system does not trust", good, wrong},
        {"the system's own trust, for a test certificate", good, NULL},
        {"a certificate for another name", make_cert("localhost", "DNS:telemetry.example", "serverAuth", &ca, -1, 30), root},
        {"a certificate that has run out", make_cert("localhost", "DNS:localhost", "serverAuth", &ca, -30, -1), root},
        {"a certificate from the future", make_cert("localhost", "DNS:localhost", "serverAuth", &ca, 10, 30), root},
        {"a certificate for clients only", make_cert("localhost", "DNS:localhost", "clientAuth", &ca, -1, 30), root},
        {"a certificate that signed itself", make_cert("localhost", "DNS:localhost", "serverAuth", NULL, -1, 30), root},
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        char what[128];
        int r = ask(&bad[i].c, "localhost", bad[i].root, OK, &v);
        snprintf(what, sizeof what, "refused: %s (%d)", bad[i].what, r);
        check(r == HTTPS_TLS && v->got[0] == 0, what);
    }

    v = start_server(NULL, OK);
    check(finish(begin("localhost", v->port, true, root, 3000)) < 0, "a server without TLS gets no request over https");
    check(ask(NULL, "127.0.0.1", NULL, OK, &v) == 200 && strcmp(v->got, REQUEST) == 0, "http:// works for a local test server");
    check(finish(begin("no-such-host.invalid", 443, true, root, 5000)) == HTTPS_LOOKUP, "a name nobody has fails");
    v = start_server(NULL, OK);
    uint16_t closed = v->port;
    close_sock(v->listener);
    int refused = finish(begin("127.0.0.1", closed, true, root, 5000));
    check(refused == HTTPS_CONNECT || refused == HTTPS_TIMEOUT, "a closed port fails");

    v = start_server(&good, NULL);
    uint64_t t = now_ms();
    check(finish(begin("localhost", v->port, true, root, 300)) == HTTPS_TIMEOUT && now_ms() - t < 1500, "a silent server is given up on in time");
    v = start_server(&good, NULL);
    uint64_t h = begin("localhost", v->port, true, root, 60000);
    while (!atomic_load(&v->handshakes)) pause_ms(2);
    check(planck_https_poll(h) == 0, "the request is still under way");
    planck_https_close(h);
    for (int i = 0; i < 100 && !atomic_load(&v->done); i++) pause_ms(20);
    check(atomic_load(&v->done), "letting go of it hangs up");

    printf("%d failed\n", failures);
    return failures != 0;
}
