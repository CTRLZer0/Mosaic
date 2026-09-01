/*
 * Mosaic — guest network policy C contract.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: header-only IP scope classifier shared by C shims and C++ policy.
 * Changelog:
 * - 2026-08-29: classify IPv4 broadcast and administratively scoped multicast as LAN traffic.
 * - 2026-08-29: make classification allocation-free/header-only for the socket boundary.
 * - 2026-08-29: initial implementation.
 */
#pragma once

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MOSAIC_NETWORK_ACCESS_NONE = 0,
    MOSAIC_NETWORK_ACCESS_LOOPBACK = 1,
    MOSAIC_NETWORK_ACCESS_LOCAL = 2,
    MOSAIC_NETWORK_ACCESS_INTERNET = 3,
};

enum {
    MOSAIC_NETWORK_SCOPE_UNSPECIFIED = 0,
    MOSAIC_NETWORK_SCOPE_LOOPBACK = 1,
    MOSAIC_NETWORK_SCOPE_LOCAL = 2,
    MOSAIC_NETWORK_SCOPE_INTERNET = 3,
    MOSAIC_NETWORK_SCOPE_OTHER = 4,
};

static inline int mosaic_network_access_from_string(const char* value) {
    if (value == NULL || value[0] == '\0') return MOSAIC_NETWORK_ACCESS_INTERNET;
    if (strcasecmp(value, "none") == 0 || strcasecmp(value, "disabled") == 0 ||
        strcasecmp(value, "off") == 0) return MOSAIC_NETWORK_ACCESS_NONE;
    if (strcasecmp(value, "loopback") == 0 || strcasecmp(value, "localhost") == 0)
        return MOSAIC_NETWORK_ACCESS_LOOPBACK;
    if (strcasecmp(value, "local") == 0 || strcasecmp(value, "lan") == 0 ||
        strcasecmp(value, "local-network") == 0) return MOSAIC_NETWORK_ACCESS_LOCAL;
    return MOSAIC_NETWORK_ACCESS_INTERNET;
}

static inline const char* mosaic_network_access_string(int access) {
    switch (access) {
        case MOSAIC_NETWORK_ACCESS_NONE: return "none";
        case MOSAIC_NETWORK_ACCESS_LOOPBACK: return "loopback";
        case MOSAIC_NETWORK_ACCESS_LOCAL: return "local";
        default: return "internet";
    }
}

static inline int mosaic_network_classify_ipv4(uint32_t networkAddress) {
    const uint32_t host = ntohl(networkAddress);
    if (host == 0) return MOSAIC_NETWORK_SCOPE_UNSPECIFIED;
    if ((host & 0xff000000u) == 0x7f000000u) return MOSAIC_NETWORK_SCOPE_LOOPBACK;
    if ((host & 0xff000000u) == 0x0a000000u ||
        (host & 0xfff00000u) == 0xac100000u ||
        (host & 0xffff0000u) == 0xc0a80000u ||
        (host & 0xffff0000u) == 0xa9fe0000u ||
        (host & 0xffffff00u) == 0xe0000000u ||
        (host & 0xff000000u) == 0xef000000u ||
        host == 0xffffffffu) {
        return MOSAIC_NETWORK_SCOPE_LOCAL;
    }
    return MOSAIC_NETWORK_SCOPE_INTERNET;
}

static inline int mosaic_network_classify_ipv6(const struct in6_addr* address) {
    static const uint8_t zero[16] = {0};
    static const uint8_t loopback[16] = {0, 0, 0, 0, 0, 0, 0, 0,
                                         0, 0, 0, 0, 0, 0, 0, 1};
    static const uint8_t mappedPrefix[12] = {0, 0, 0, 0, 0, 0, 0, 0,
                                             0, 0, 0xff, 0xff};
    if (address == NULL) return MOSAIC_NETWORK_SCOPE_OTHER;
    if (memcmp(address->s6_addr, zero, sizeof(zero)) == 0)
        return MOSAIC_NETWORK_SCOPE_UNSPECIFIED;
    if (memcmp(address->s6_addr, loopback, sizeof(loopback)) == 0)
        return MOSAIC_NETWORK_SCOPE_LOOPBACK;
    if (memcmp(address->s6_addr, mappedPrefix, sizeof(mappedPrefix)) == 0) {
        uint32_t v4 = 0;
        memcpy(&v4, address->s6_addr + 12, sizeof(v4));
        return mosaic_network_classify_ipv4(v4);
    }
    const uint8_t first = address->s6_addr[0];
    const uint8_t second = address->s6_addr[1];
    if ((first & 0xfeu) == 0xfcu ||
        (first == 0xfeu && (second & 0xc0u) == 0x80u)) {
        return MOSAIC_NETWORK_SCOPE_LOCAL;
    }
    if (first == 0xffu) {
        const uint8_t multicastScope = second & 0x0fu;
        return multicastScope <= 5 ? MOSAIC_NETWORK_SCOPE_LOCAL
                                   : MOSAIC_NETWORK_SCOPE_INTERNET;
    }
    return MOSAIC_NETWORK_SCOPE_INTERNET;
}

static inline int mosaic_network_classify_sockaddr(const struct sockaddr* address,
                                                    socklen_t length) {
    if (address == NULL || length < sizeof(sa_family_t)) return MOSAIC_NETWORK_SCOPE_OTHER;
    if (address->sa_family == AF_INET) {
        if (length < sizeof(struct sockaddr_in)) return MOSAIC_NETWORK_SCOPE_OTHER;
        const struct sockaddr_in* v4 = (const struct sockaddr_in*)address;
        return mosaic_network_classify_ipv4(v4->sin_addr.s_addr);
    }
    if (address->sa_family == AF_INET6) {
        if (length < sizeof(struct sockaddr_in6)) return MOSAIC_NETWORK_SCOPE_OTHER;
        const struct sockaddr_in6* v6 = (const struct sockaddr_in6*)address;
        return mosaic_network_classify_ipv6(&v6->sin6_addr);
    }
    return MOSAIC_NETWORK_SCOPE_OTHER;
}

static inline int mosaic_network_sockaddr_allowed_for_access(
    int access, const struct sockaddr* address, socklen_t length, int binding) {
    if (address == NULL) return 1;
    const int scope = mosaic_network_classify_sockaddr(address, length);
    if (scope == MOSAIC_NETWORK_SCOPE_OTHER) return 1;
    if (scope == MOSAIC_NETWORK_SCOPE_UNSPECIFIED) {
        return binding && (access == MOSAIC_NETWORK_ACCESS_LOCAL ||
                           access == MOSAIC_NETWORK_ACCESS_INTERNET);
    }
    if (access == MOSAIC_NETWORK_ACCESS_NONE) return 0;
    if (scope == MOSAIC_NETWORK_SCOPE_LOOPBACK) return 1;
    if (scope == MOSAIC_NETWORK_SCOPE_LOCAL)
        return access == MOSAIC_NETWORK_ACCESS_LOCAL || access == MOSAIC_NETWORK_ACCESS_INTERNET;
    return access == MOSAIC_NETWORK_ACCESS_INTERNET;
}

/// Current guest policy. Read at the socket boundary because an extension
/// process may service a later request with a different guest policy.
static inline int mosaic_network_sockaddr_allowed(const struct sockaddr* address,
                                                  socklen_t length,
                                                  int binding) {
    const int access = mosaic_network_access_from_string(getenv("MOSAIC_NETWORK_ACCESS"));
    return mosaic_network_sockaddr_allowed_for_access(access, address, length, binding);
}

static inline const char* mosaic_network_access_name(void) {
    return mosaic_network_access_string(
        mosaic_network_access_from_string(getenv("MOSAIC_NETWORK_ACCESS")));
}

#ifdef __cplusplus
}
#endif
