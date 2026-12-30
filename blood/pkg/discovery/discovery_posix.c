/*
 * Copyright (c) Planck contributors. Licensed under the Apache License, Version 2.0.
 *
 * POSIX socket option & interface-broadcast helpers for planck.discovery:
 * - SO_BROADCAST for UDP LAN discovery probes/announcements
 * - SO_REUSEADDR + SO_REUSEPORT for shared discovery port binding
 * - getifaddrs enumeration of IFF_UP|IFF_BROADCAST non-loopback IPv4 interfaces
 */
#define _DEFAULT_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE 1
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>

int32_t planck_disc_enable_broadcast(uint64_t fd) {
    if (fd > (uint64_t)INT_MAX) {
        errno = EBADF;
        return -1;
    }
    int one = 1;
    if (setsockopt((int)fd, SOL_SOCKET, SO_BROADCAST, &one, (socklen_t)sizeof(one)) != 0) {
        return -1;
    }
    return 0;
}

int32_t planck_disc_enable_reuse(uint64_t fd) {
    if (fd > (uint64_t)INT_MAX) {
        errno = EBADF;
        return -1;
    }
    int one = 1;
    if (setsockopt((int)fd, SOL_SOCKET, SO_REUSEADDR, &one, (socklen_t)sizeof(one)) != 0) {
        return -1;
    }
#ifdef SO_REUSEPORT
    if (setsockopt((int)fd, SOL_SOCKET, SO_REUSEPORT, &one, (socklen_t)sizeof(one)) != 0) {
        return -1;
    }
#endif
    return 0;
}

/* Windows only. Here SO_REUSEADDR and SO_REUSEPORT precede an ordinary bind. */
int32_t planck_disc_bind_shared(uint64_t fd, const uint8_t *ip, size_t ip_len, uint32_t port, uint32_t scope) {
    (void)fd;
    (void)ip;
    (void)ip_len;
    (void)port;
    (void)scope;
    errno = ENOTSUP;
    return -1;
}

static uint8_t mask_prefix_bits(uint32_t mask_host_order) {
    uint8_t bits = 0;
    while ((mask_host_order & 0x80000000u) != 0u) {
        bits++;
        mask_host_order <<= 1;
    }
    return bits;
}

/*
 * Writes 5-byte records [ip0, ip1, ip2, ip3, prefix_bits] for each up,
 * broadcast-capable, non-loopback IPv4 interface with prefix_bits < 31.
 * Returns total bytes written (multiple of 5), or -1 on error.
 */
int32_t planck_disc_broadcast_addrs(uint8_t *out_ptr, size_t out_len) {
    if (out_ptr == NULL && out_len > 0) {
        errno = EINVAL;
        return -1;
    }
    struct ifaddrs *ifap = NULL;
    if (getifaddrs(&ifap) != 0) {
        return -1;
    }

    size_t written = 0;
    for (struct ifaddrs *ifa = ifap; ifa != NULL; ifa = ifa->ifa_next) {
        if (ifa->ifa_addr == NULL || ifa->ifa_netmask == NULL) {
            continue;
        }
        unsigned int flags = ifa->ifa_flags;
        if ((flags & IFF_UP) == 0 || (flags & IFF_BROADCAST) == 0 || (flags & IFF_LOOPBACK) != 0) {
            continue;
        }
        if (ifa->ifa_addr->sa_family != AF_INET) {
            continue;
        }
        const struct sockaddr_in *sin = (const struct sockaddr_in *)ifa->ifa_addr;
        const struct sockaddr_in *msk = (const struct sockaddr_in *)ifa->ifa_netmask;
        uint32_t mask_host = ntohl(msk->sin_addr.s_addr);
        uint8_t bits = mask_prefix_bits(mask_host);
        if (bits >= 31) {
            continue;
        }
        if (written + 5 > out_len) {
            break;
        }
        memcpy(out_ptr + written, &sin->sin_addr.s_addr, 4);
        out_ptr[written + 4] = bits;
        written += 5;
    }

    freeifaddrs(ifap);
    return (int32_t)written;
}
