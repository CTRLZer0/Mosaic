/*
 * Mosaic — guest network policy.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: IPv4/IPv6 scope classification and policy evaluation.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#include <mosaic/process/NetworkPolicy.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <string>

#include <arpa/inet.h>
#include <netinet/in.h>

namespace mosaic::process {
namespace {

std::string lower(std::string_view value) {
    std::string result(value);
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return result;
}

NetworkAddressScope classifyIPv4(uint32_t networkAddress) noexcept {
    const uint32_t host = ntohl(networkAddress);
    if (host == 0) return NetworkAddressScope::Unspecified;
    if ((host & 0xff000000u) == 0x7f000000u) return NetworkAddressScope::Loopback;
    if ((host & 0xff000000u) == 0x0a000000u ||
        (host & 0xfff00000u) == 0xac100000u ||
        (host & 0xffff0000u) == 0xc0a80000u ||
        (host & 0xffff0000u) == 0xa9fe0000u ||
        (host & 0xffffff00u) == 0xe0000000u) {
        return NetworkAddressScope::LocalNetwork;
    }
    return NetworkAddressScope::Internet;
}

bool isIPv4Mapped(const in6_addr& address) noexcept {
    static constexpr std::array<uint8_t, 12> prefix = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff
    };
    return std::memcmp(address.s6_addr, prefix.data(), prefix.size()) == 0;
}

NetworkAddressScope classifyIPv6(const in6_addr& address) noexcept {
    static constexpr std::array<uint8_t, 16> zero{};
    static constexpr std::array<uint8_t, 16> loopback = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1
    };
    if (std::memcmp(address.s6_addr, zero.data(), zero.size()) == 0)
        return NetworkAddressScope::Unspecified;
    if (std::memcmp(address.s6_addr, loopback.data(), loopback.size()) == 0)
        return NetworkAddressScope::Loopback;

    if (isIPv4Mapped(address)) {
        uint32_t v4 = 0;
        std::memcpy(&v4, address.s6_addr + 12, sizeof(v4));
        return classifyIPv4(v4);
    }

    const uint8_t first = address.s6_addr[0];
    const uint8_t second = address.s6_addr[1];
    if ((first & 0xfeu) == 0xfcu ||
        (first == 0xfeu && (second & 0xc0u) == 0x80u)) {
        return NetworkAddressScope::LocalNetwork;
    }
    if (first == 0xffu) {
        const uint8_t multicastScope = second & 0x0fu;
        return multicastScope <= 5
            ? NetworkAddressScope::LocalNetwork
            : NetworkAddressScope::Internet;
    }
    return NetworkAddressScope::Internet;
}

}  // namespace

NetworkAccess networkAccessFromString(std::string_view value) noexcept {
    const std::string normalized = lower(value);
    if (normalized == "none" || normalized == "disabled" || normalized == "off")
        return NetworkAccess::None;
    if (normalized == "loopback" || normalized == "localhost")
        return NetworkAccess::Loopback;
    if (normalized == "local" || normalized == "lan" || normalized == "local-network")
        return NetworkAccess::LocalNetwork;
    return NetworkAccess::Internet;
}

const char* networkAccessName(NetworkAccess access) noexcept {
    switch (access) {
        case NetworkAccess::None: return "none";
        case NetworkAccess::Loopback: return "loopback";
        case NetworkAccess::LocalNetwork: return "local";
        case NetworkAccess::Internet: return "internet";
    }
    return "internet";
}

NetworkAddressScope classifyNetworkAddress(const sockaddr* address,
                                           socklen_t length) noexcept {
    if (address == nullptr || length < sizeof(sa_family_t))
        return NetworkAddressScope::Other;
    if (address->sa_family == AF_INET) {
        if (length < sizeof(sockaddr_in)) return NetworkAddressScope::Other;
        return classifyIPv4(reinterpret_cast<const sockaddr_in*>(address)->sin_addr.s_addr);
    }
    if (address->sa_family == AF_INET6) {
        if (length < sizeof(sockaddr_in6)) return NetworkAddressScope::Other;
        return classifyIPv6(reinterpret_cast<const sockaddr_in6*>(address)->sin6_addr);
    }
    return NetworkAddressScope::Other;
}

bool NetworkPolicy::allows(const sockaddr* address, socklen_t length,
                           bool binding) const noexcept {
    if (address == nullptr) return true;
    const NetworkAddressScope scope = classifyNetworkAddress(address, length);

    // Unix-domain sockets and platform-private families stay under the native
    // iOS sandbox. Mosaic's IP policy does not second-guess those namespaces.
    if (scope == NetworkAddressScope::Other) return true;

    if (scope == NetworkAddressScope::Unspecified) {
        return binding && (access_ == NetworkAccess::LocalNetwork ||
                           access_ == NetworkAccess::Internet);
    }
    if (access_ == NetworkAccess::None) return false;
    if (scope == NetworkAddressScope::Loopback) return true;
    if (scope == NetworkAddressScope::LocalNetwork)
        return access_ == NetworkAccess::LocalNetwork || access_ == NetworkAccess::Internet;
    return access_ == NetworkAccess::Internet;
}

}  // namespace mosaic::process
