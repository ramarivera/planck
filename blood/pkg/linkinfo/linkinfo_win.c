/*
 * Copyright (c) Planck contributors. Licensed under the Apache License, Version 2.0.
 *
 * Windows IP Helper backend for planck.linkinfo: resolves the local interface
 * routing to a remote IP via GetBestInterfaceEx + GetAdaptersAddresses without
 * sending packets.
 */
#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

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

    size_t expected = is_v6 ? 16u : 4u;
    if (addr_len != expected) {
        errno = EINVAL;
        return -1;
    }

    struct sockaddr_storage dst;
    memset(&dst, 0, sizeof(dst));
    if (!is_v6) {
        struct sockaddr_in *sin = (struct sockaddr_in *)&dst;
        sin->sin_family = AF_INET;
        memcpy(&sin->sin_addr, addr_ptr, 4u);
    } else {
        struct sockaddr_in6 *sin6 = (struct sockaddr_in6 *)&dst;
        sin6->sin6_family = AF_INET6;
        memcpy(&sin6->sin6_addr, addr_ptr, 16u);
    }

    DWORD best_idx = 0;
    DWORD grc = GetBestInterfaceEx((struct sockaddr *)&dst, &best_idx);
    if (grc != NO_ERROR) {
        if (grc == ERROR_NETWORK_UNREACHABLE || grc == ERROR_HOST_UNREACHABLE || grc == ERROR_NOT_FOUND) {
            errno = ENOENT;
        } else {
            errno = EIO;
        }
        return -1;
    }

    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG sz = 16384u;
    IP_ADAPTER_ADDRESSES *list = NULL;
    for (int attempt = 0; attempt < 4; attempt++) {
        if (sz > (16u * 1024u * 1024u)) {
            errno = ENOMEM;
            return -1;
        }
        list = (IP_ADAPTER_ADDRESSES *)malloc(sz);
        if (!list) {
            errno = ENOMEM;
            return -1;
        }
        ULONG rc = GetAdaptersAddresses(AF_UNSPEC, flags, NULL, list, &sz);
        if (rc == ERROR_SUCCESS) {
            break;
        }
        free(list);
        list = NULL;
        if (rc != ERROR_BUFFER_OVERFLOW) {
            errno = EIO;
            return -1;
        }
    }
    if (!list) {
        errno = EIO;
        return -1;
    }

    int32_t out_len = -1;
    int saved_err = ENOENT;
    for (IP_ADAPTER_ADDRESSES *a = list; a != NULL; a = a->Next) {
        if (!best_idx || (is_v6 ? a->Ipv6IfIndex : a->IfIndex) != best_idx) {
            continue;
        }
        char utf8[256];
        size_t nlen = 0;
        memset(utf8, 0, sizeof(utf8));
        if (a->FriendlyName) {
            int n = WideCharToMultiByte(
                CP_UTF8, 0, a->FriendlyName, -1, utf8, (int)(sizeof(utf8) - 1u), NULL, NULL);
            if (n > 1) {
                nlen = (size_t)(n - 1);
            }
        }
        if (nlen == 0 && a->AdapterName) {
            nlen = strlen(a->AdapterName);
            if (nlen >= sizeof(utf8)) {
                nlen = sizeof(utf8) - 1u;
            }
            memcpy(utf8, a->AdapterName, nlen);
        }
        if (nlen == 0) {
            saved_err = ENOENT;
            break;
        }
        if (nlen > name_len) {
            saved_err = ENAMETOOLONG;
            break;
        }
        memcpy(name_ptr, utf8, nlen);
        out_len = (int32_t)nlen;
        saved_err = 0;
        break;
    }

    free(list);
    if (out_len < 0) {
        errno = saved_err;
    }
    return out_len;
}

#else
typedef int planck_linkinfo_win_non_windows_tu;
#endif
