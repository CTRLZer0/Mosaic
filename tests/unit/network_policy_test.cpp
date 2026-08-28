/*
 * Mosaic — guest network policy tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/NetworkPolicy.h>

#include "TestSupport.h"

#include <arpa/inet.h>

using mosaic::process::NetworkAccess;
using mosaic::process::NetworkAddressScope;
using mosaic::process::NetworkPolicy;
using mosaic::process::classifyNetworkAddress;
using mosaic::process::networkAccessFromString;

namespace {

sockaddr_in ipv4(const char* address) {
    sockaddr_in result{};
    result.sin_family = AF_INET;
    require(inet_pton(AF_INET, address, &result.sin_addr) == 1,
            "IPv4 fixture parses");
    return result;
}

sockaddr_in6 ipv6(const char* address) {
    sockaddr_in6 result{};
    result.sin6_family = AF_INET6;
    require(inet_pton(AF_INET6, address, &result.sin6_addr) == 1,
            "IPv6 fixture parses");
    return result;
}

}  // namespace

int main() {
    require(networkAccessFromString("off") == NetworkAccess::None,
            "off maps to no network");
    require(networkAccessFromString("localhost") == NetworkAccess::Loopback,
            "localhost maps to loopback");
    require(networkAccessFromString("lan") == NetworkAccess::LocalNetwork,
            "lan maps to local network");
    require(networkAccessFromString("anything-else") == NetworkAccess::Internet,
            "unknown policy remains backwards-compatible internet access");

    const auto loopback4 = ipv4("127.0.0.1");
    const auto private4 = ipv4("192.168.1.20");
    const auto linkLocal4 = ipv4("169.254.10.20");
    const auto mdns4 = ipv4("224.0.0.251");
    const auto global4 = ipv4("1.1.1.1");
    const auto wildcard4 = ipv4("0.0.0.0");

    require(classifyNetworkAddress((const sockaddr*)&loopback4, sizeof(loopback4)) ==
                NetworkAddressScope::Loopback,
            "IPv4 loopback classification");
    require(classifyNetworkAddress((const sockaddr*)&private4, sizeof(private4)) ==
                NetworkAddressScope::LocalNetwork,
            "RFC1918 classification");
    require(classifyNetworkAddress((const sockaddr*)&linkLocal4, sizeof(linkLocal4)) ==
                NetworkAddressScope::LocalNetwork,
            "IPv4 link-local classification");
    require(classifyNetworkAddress((const sockaddr*)&mdns4, sizeof(mdns4)) ==
                NetworkAddressScope::LocalNetwork,
            "IPv4 link-local multicast classification");
    require(classifyNetworkAddress((const sockaddr*)&global4, sizeof(global4)) ==
                NetworkAddressScope::Internet,
            "global IPv4 classification");

    NetworkPolicy none(NetworkAccess::None);
    NetworkPolicy loopback(NetworkAccess::Loopback);
    NetworkPolicy local(NetworkAccess::LocalNetwork);
    NetworkPolicy internet(NetworkAccess::Internet);

    require(!none.allows((const sockaddr*)&loopback4, sizeof(loopback4)),
            "none denies IP loopback");
    require(loopback.allows((const sockaddr*)&loopback4, sizeof(loopback4)),
            "loopback policy permits loopback");
    require(!loopback.allows((const sockaddr*)&private4, sizeof(private4)),
            "loopback policy denies LAN");
    require(local.allows((const sockaddr*)&private4, sizeof(private4)),
            "local policy permits RFC1918");
    require(local.allows((const sockaddr*)&mdns4, sizeof(mdns4)),
            "local policy permits mDNS multicast");
    require(!local.allows((const sockaddr*)&global4, sizeof(global4)),
            "local policy denies internet");
    require(internet.allows((const sockaddr*)&global4, sizeof(global4)),
            "internet policy permits global destinations");

    require(!loopback.allows((const sockaddr*)&wildcard4, sizeof(wildcard4), true),
            "loopback policy denies wildcard bind");
    require(local.allows((const sockaddr*)&wildcard4, sizeof(wildcard4), true),
            "local policy permits wildcard bind");
    require(!local.allows((const sockaddr*)&wildcard4, sizeof(wildcard4), false),
            "wildcard is not an outbound destination");

    const auto loopback6 = ipv6("::1");
    const auto local6 = ipv6("fd00::1");
    const auto linkLocal6 = ipv6("fe80::1");
    const auto mdns6 = ipv6("ff02::fb");
    const auto global6 = ipv6("2606:4700:4700::1111");
    const auto mappedPrivate = ipv6("::ffff:10.0.0.2");

    require(loopback.allows((const sockaddr*)&loopback6, sizeof(loopback6)),
            "IPv6 loopback permitted");
    require(local.allows((const sockaddr*)&local6, sizeof(local6)),
            "IPv6 ULA permitted");
    require(local.allows((const sockaddr*)&linkLocal6, sizeof(linkLocal6)),
            "IPv6 link-local permitted");
    require(local.allows((const sockaddr*)&mdns6, sizeof(mdns6)),
            "IPv6 mDNS permitted");
    require(local.allows((const sockaddr*)&mappedPrivate, sizeof(mappedPrivate)),
            "IPv4-mapped private IPv6 permitted");
    require(!local.allows((const sockaddr*)&global6, sizeof(global6)),
            "local policy denies global IPv6");
    require(internet.allows((const sockaddr*)&global6, sizeof(global6)),
            "internet policy permits global IPv6");

    return 0;
}
