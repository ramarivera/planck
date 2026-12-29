/*
 * Copyright (c) Planck contributors. Licensed under the Apache License, Version 2.0.
 *
 * POSIX helper for planck.linkinfo: asks the kernel which local address routes to
 * a remote IP (via UDP connect + getsockname, sending zero packets) and returns the
 * owning interface name via getifaddrs.
 */
#define _POSIX_C_SOURCE 200809L
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE 1
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int open_udp_socket(int family) {
    int type = SOCK_DGRAM;
#ifdef SOCK_CLOEXEC
    type |= SOCK_CLOEXEC;
#endif
    return socket(family, type, 0);
}

int32_t planck_linkinfo_route_iface(
    int32_t is_v6,
    const uint8_t *addr_ptr,
    size_t addr_len,
    uint8_t *name_ptr,
    size_t name_len
) {
    if (addr_ptr == NULL || name_ptr == NULL || name_len == 0) {
        errno = EINVAL;
        return -1;
    }

    int family = is_v6 ? AF_INET6 : AF_INET;
    size_t expected = is_v6 ? 16 : 4;
    if (addr_len != expected) {
        errno = EINVAL;
        return -1;
    }

    /* Zero is reserved for a failed Linux dial. Only that case can
     * use /proc/net/route. A lookup error must preserve the caller's link. */
#ifdef __linux__
    const int32_t dial_failure = 0;
#else
    const int32_t dial_failure = -1;
#endif
    int fd = open_udp_socket(family);
    if (fd < 0) {
        return dial_failure;
    }

    struct sockaddr_storage dst;
    memset(&dst, 0, sizeof(dst));
    socklen_t dst_len = 0;
    if (!is_v6) {
        struct sockaddr_in *sin = (struct sockaddr_in *)&dst;
        sin->sin_family = AF_INET;
        sin->sin_port = htons(9);
        memcpy(&sin->sin_addr, addr_ptr, 4);
        dst_len = (socklen_t)sizeof(struct sockaddr_in);
    } else {
        struct sockaddr_in6 *sin6 = (struct sockaddr_in6 *)&dst;
        sin6->sin6_family = AF_INET6;
        sin6->sin6_port = htons(9);
        memcpy(&sin6->sin6_addr, addr_ptr, 16);
        dst_len = (socklen_t)sizeof(struct sockaddr_in6);
    }

    if (connect(fd, (const struct sockaddr *)&dst, dst_len) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return dial_failure;
    }

    struct sockaddr_storage local;
    memset(&local, 0, sizeof(local));
    socklen_t local_len = (socklen_t)sizeof(local);
    if (getsockname(fd, (struct sockaddr *)&local, &local_len) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    close(fd);

    struct ifaddrs *ifap = NULL;
    if (getifaddrs(&ifap) != 0) {
        return -1;
    }

    int32_t out_len = -1;
    int saved_err = ENOENT;
    for (struct ifaddrs *ifa = ifap; ifa != NULL; ifa = ifa->ifa_next) {
        if (ifa->ifa_addr == NULL || ifa->ifa_name == NULL) {
            continue;
        }
        if (ifa->ifa_addr->sa_family != local.ss_family) {
            continue;
        }
        int matched = 0;
        if (local.ss_family == AF_INET) {
            const struct sockaddr_in *a = (const struct sockaddr_in *)ifa->ifa_addr;
            const struct sockaddr_in *b = (const struct sockaddr_in *)&local;
            matched = (memcmp(&a->sin_addr, &b->sin_addr, 4) == 0);
        } else if (local.ss_family == AF_INET6) {
            const struct sockaddr_in6 *a = (const struct sockaddr_in6 *)ifa->ifa_addr;
            const struct sockaddr_in6 *b = (const struct sockaddr_in6 *)&local;
            matched = (memcmp(&a->sin6_addr, &b->sin6_addr, 16) == 0);
        }
        if (matched) {
            size_t nlen = strlen(ifa->ifa_name);
            if (nlen > name_len) {
                saved_err = ENAMETOOLONG;
                break;
            }
            memcpy(name_ptr, ifa->ifa_name, nlen);
            out_len = (int32_t)nlen;
            saved_err = 0;
            break;
        }
    }

    freeifaddrs(ifap);
    if (out_len < 0) {
        errno = saved_err;
    }
    return out_len;
}
