/*
 * Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
 * Portions adapted from anomalyco/blood pkg/quic/quic_shim.c,
 * Copyright (c) 2026 Anomaly, licensed under the MIT License.
 */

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

int32_t planck_quic_tune_udp_fd(uint64_t fd, uint32_t buf_bytes) {
    if (fd == UINT64_MAX) return PQ_ERR_INVALID_ARG;
    int sz = (buf_bytes > (uint32_t)INT_MAX) ? INT_MAX : (int)buf_bytes;
    while (sz >= 262144) {
        int r1 = setsockopt(fd, SOL_SOCKET, SO_RCVBUF, (const char *)&sz, (socklen_t)sizeof(sz));
        int r2 = setsockopt(fd, SOL_SOCKET, SO_SNDBUF, (const char *)&sz, (socklen_t)sizeof(sz));
        if (r1 == 0 && r2 == 0) return PQ_OK;
        sz /= 2;
    }
    return PQ_OK;
}

#define PQ_UDP_BATCH_MAX 64u

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

/* The iOS SDK has no public sendmsg_x/recvmsg_x API. Use POSIX there. */
#if defined(__APPLE__) && TARGET_OS_OSX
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
    uint64_t fd,
    const pq_addr *remote,
    const uint8_t *buf,
    const uint32_t *lens,
    size_t count,
    size_t *sent_out
) {
    if (fd == UINT64_MAX || !remote || !buf || !lens || !sent_out) return PQ_ERR_INVALID_ARG;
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

#if defined(__APPLE__) && TARGET_OS_OSX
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
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS || errno == EINTR || errno == EMSGSIZE) {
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
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS || errno == EINTR || errno == EMSGSIZE) {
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
        int64_t n = msg_name
            ? sendto(fd, (const char *)buf + off, lens[i], 0, (const struct sockaddr *)msg_name, slen)
            : send(fd, (const char *)buf + off, lens[i], 0);
        if (n < 0) {
#ifdef _WIN32
            int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK || err == WSAENOBUFS || err == WSAEINTR || err == WSAEMSGSIZE) break;
#else
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS || errno == EINTR || errno == EMSGSIZE) break;
#endif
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
    uint64_t fd,
    uint8_t *buf,
    size_t slot_stride,
    uint32_t *lens_out,
    pq_addr *addrs_out,
    size_t max_pkts,
    size_t *recv_out
) {
    if (fd == UINT64_MAX || !buf || slot_stride == 0 || !lens_out || !addrs_out || !recv_out) {
        return PQ_ERR_INVALID_ARG;
    }
    *recv_out = 0;
    if (max_pkts == 0) return PQ_OK;
    if (max_pkts > PQ_UDP_BATCH_MAX) max_pkts = PQ_UDP_BATCH_MAX;

    struct sockaddr_storage addrs[PQ_UDP_BATCH_MAX];
#if (defined(__APPLE__) && TARGET_OS_OSX) || defined(__linux__)
    struct iovec iovs[PQ_UDP_BATCH_MAX];
#endif

#if defined(__APPLE__) && TARGET_OS_OSX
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
#ifdef _WIN32
    const int flags = 0;
#else
    const int flags = MSG_DONTWAIT;
#endif
    size_t got = 0;
    for (size_t i = 0; i < max_pkts; i++) {
        socklen_t alen = (socklen_t)sizeof(addrs[i]);
        int64_t n = recvfrom(fd, (char *)buf + i * slot_stride, slot_stride, flags, (struct sockaddr *)&addrs[i], &alen);
        if (n < 0) {
#ifdef _WIN32
            int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK || err == WSAEINTR) break;
#else
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break;
#endif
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
    uint64_t fd,
    void *ptr,
    const pq_addr *local,
    uint64_t now_ns,
    size_t max_pkts,
    size_t *read_out
) {
    pq_conn *c = (pq_conn *)ptr;
    if (fd == UINT64_MAX || !c || !c->conn || !local || !read_out) return PQ_ERR_INVALID_ARG;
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
