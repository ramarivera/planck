// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Standalone Linux test. Include the shim once and intercept only sendmmsg.
#define _GNU_SOURCE 1
#include <sys/socket.h>
#include <stdlib.h>

static int scripted_send(int, struct mmsghdr *, unsigned int, int);
#define sendmmsg scripted_send
#include "../pkg/transport_core/udp_media_shim.c"
#undef sendmmsg

#define CHECK(expr) do { if (!(expr)) abort(); } while (0)

static uint8_t payload[128];
static uint32_t lengths[65] = { 3, 0, 2, 1 };
static pu_addr peer = { .ip = { 127, 0, 0, 1 }, .port = 9000, .family = 4 };
static size_t limit, accepted, calls;
static const int *steps;
static size_t step_count;

static int scripted_send(int fd, struct mmsghdr *msgs, unsigned int count, int flags) {
    CHECK(fd == 42 && flags == MSG_DONTWAIT);
    CHECK(calls < step_count && count == limit - accepted);
    size_t off = 0;
    for (size_t i = 0; i < accepted; ++i) off += lengths[i];
    for (size_t i = 0; i < count; ++i) {
        struct msghdr *h = &msgs[i].msg_hdr;
        CHECK(h->msg_name && h->msg_name == msgs[0].msg_hdr.msg_name);
        CHECK(h->msg_namelen == sizeof(struct sockaddr_in));
        struct sockaddr_in addr;
        memcpy(&addr, h->msg_name, sizeof(addr));
        CHECK(addr.sin_family == AF_INET && addr.sin_port == htons(peer.port));
        CHECK(memcmp(&addr.sin_addr, peer.ip, 4) == 0);
        CHECK(!h->msg_control && !h->msg_controllen && !h->msg_flags);
        CHECK(h->msg_iovlen == 1 && h->msg_iov);
        CHECK(h->msg_iov->iov_base == payload + off);
        CHECK(h->msg_iov->iov_len == lengths[accepted + i]);
        off += lengths[accepted + i];
    }
    int result = steps[calls++];
    if (result < 0) {
        errno = -result;
        return -1;
    }
    CHECK((unsigned int)result <= count);
    accepted += (size_t)result;
    return result;
}

static void check_batch(size_t count, size_t bytes, const int *script,
                        size_t nsteps, int expected_rc, size_t expected_sent) {
    limit = count > 64 ? 64 : count;
    accepted = calls = 0;
    steps = script;
    step_count = nsteps;
    size_t sent = SIZE_MAX;
    int rc = planck_udp_send_batch(42, &peer, payload, bytes, lengths, count, &sent);
    CHECK(rc == expected_rc && sent == expected_sent);
    CHECK(calls == nsteps && accepted == expected_sent);
}

int main(void) {
    check_batch(0, 0, NULL, 0, PU_OK, 0);
    check_batch(4, 5, NULL, 0, PU_ERR_INVALID_ARG, 0);
    check_batch(4, 6, (int[]){4}, 1, PU_OK, 4);
    check_batch(4, 6, (int[]){1, 2, 1}, 3, PU_OK, 4);
    check_batch(4, 6, (int[]){2, 0}, 2, PU_OK, 2);
    check_batch(4, 6, (int[]){-EAGAIN}, 1, PU_OK, 0);
    check_batch(4, 6, (int[]){1, -EAGAIN}, 2, PU_OK, 1);
    check_batch(4, 6, (int[]){2, -ENOBUFS}, 2, PU_OK, 2);
    check_batch(4, 6, (int[]){3, -EINTR}, 2, PU_OK, 3);
    check_batch(4, 6, (int[]){-EMSGSIZE}, 1, PU_ERR_IO, 0);
    // A hard error after progress has sendmmsg's short-success semantics.
    check_batch(4, 6, (int[]){1, -EMSGSIZE}, 2, PU_OK, 1);
    check_batch(4, 6, (int[]){2, 1, -EIO}, 3, PU_OK, 3);
    check_batch(4, 6, (int[]){-EIO}, 1, PU_ERR_IO, 0);
    for (size_t i = 0; i < 64; ++i) lengths[i] = 2;
    lengths[64] = UINT32_MAX;
    check_batch(65, sizeof(payload), (int[]){63, 1}, 2, PU_OK, 64);
    return 0;
}
