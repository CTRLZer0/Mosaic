/*
 * Mosaic — guest network policy tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/NetworkPolicy.h>

#include "TestSupport.h"

#include <arpa/inet.h>
#include <cstring>

using mosaic::process::NetworkAccess;
using mosaic::process::NetworkAddressScope;
using mosaic::process::NetworkPolicy;
using mosaic::process::classifyNetworkAddress;
using mosaic::process::networkAccessFromString;

namespace {

sockaddr_in ipv4(const char* address) {
    sockaddr_in result{};
    result.sin_family = AF_INET;
    MOSAIC_TEST_CHECK(inet_pton(AF_INET, address, &result.sin_addr) == 1);
    return result;
}

sockaddr_in6 ipv6(const char* address) {
    sockaddr_in6 result{};
    result.sin6_family = AF_INET6;
    MOSAIC_TEST_CHECK(inet_pton(AF_INET6, address, &result.sin6_addr) == 1);
    return result;
}

}  // namespace

int main() {
    MOSAIC_TEST_CHECK(networkAccessFromString("off") == NetworkAccess::None);
    MOSAIC_TEST_CHECK(networkAccessFromString("localhost") == NetworkAccess::Loopback);
    MOSAIC_TEST_CHECK(networkAccessFromString("lan") == NetworkAccess::LocalNetwork);
    MOSAIC_TEST_CHECK(networkAccessFromString("anything-else") == NetworkAccess::Internet);

    const auto loopback4 = ipv4("127.0.0.1");
    const auto private4 = ipv4("192.168.1.20");
    const auto linkLocal4 = ipv4("169.254.10.20");
    const auto mdns4 = ipv4("224.0.0.251");
    const auto global4 = ipv4("1.1.1.1");
    const auto wildcard4 = ipv4("0.0.0.0");

    MOSAIC_TEST_CHECK(classifyNetworkAddress((const sockaddr*)&loopback4, sizeof(loopback4)) ==
                      NetworkAddressScope::Loopback);
    MOSAIC_TEST_CHECK(classifyNetworkAddress((const sockaddr*)&private4, sizeof(private4)) ==
                      NetworkAddressScope::LocalNetwork);
    MOSAIC_TEST_CHECK(classifyNetworkAddress((const sockaddr*)&linkLocal4, sizeof(linkLocal4)) ==
                      NetworkAddressScope::LocalNetwork);
    MOSAIC_TEST_CHECK(classifyNetworkAddress((const sockaddr*)&mdns4, sizeof(mdns4)) ==
                      NetworkAddressScope::LocalNetwork);
    MOSAIC_TEST_CHECK(classifyNetworkAddress((const sockaddr*)&global4, sizeof(global4)) ==
                      NetworkAddressScope::Internet);

    NetworkPolicy none(NetworkAccess::None);
    NetworkPolicy loopback(NetworkAccess::Loopback);
    NetworkPolicy local(NetworkAccess::LocalNetwork);
    NetworkPolicy internet(NetworkAccess::Internet);

    MOSAIC_TEST_CHECK(!none.allows((const sockaddr*)&loopback4, sizeof(loopback4)));
    MOSAIC_TEST_CHECK(loopback.allows((const sockaddr*)&loopback4, sizeof(loopback4)));
    MOSAIC_TEST_CHECK(!loopback.allows((const sockaddr*)&private4, sizeof(private4)));
    MOSAIC_TEST_CHECK(local.allows((const sockaddr*)&private4, sizeof(private4)));
    MOSAIC_TEST_CHECK(local.allows((const sockaddr*)&mdns4, sizeof(mdns4)));
    MOSAIC_TEST_CHECK(!local.allows((const sockaddr*)&global4, sizeof(global4)));
    MOSAIC_TEST_CHECK(internet.allows((const sockaddr*)&global4, sizeof(global4)));

    MOSAIC_TEST_CHECK(!loopback.allows((const sockaddr*)&wildcard4, sizeof(wildcard4), true));
    MOSAIC_TEST_CHECK(local.allows((const sockaddr*)&wildcard4, sizeof(wildcard4), true));
    MOSAIC_TEST_CHECK(!local.allows((const sockaddr*)&wildcard4, sizeof(wildcard4), false));

    const auto loopback6 = ipv6("::1");
    const auto local6 = ipv6("fd00::1");
    const auto linkLocal6 = ipv6("fe80::1");
    const auto mdns6 = ipv6("ff02::fb");
    const auto global6 = ipv6("2606:4700:4700::1111");
    const auto mappedPrivate = ipv6("::ffff:10.0.0.2");

    MOSAIC_TEST_CHECK(loopback.allows((const sockaddr*)&loopback6, sizeof(loopback6)));
    MOSAIC_TEST_CHECK(local.allows((const sockaddr*)&local6, sizeof(local6)));
    MOSAIC_TEST_CHECK(local.allows((const sockaddr*)&linkLocal6, sizeof(linkLocal6)));
    MOSAIC_TEST_CHECK(local.allows((const sockaddr*)&mdns6, sizeof(mdns6)));
    MOSAIC_TEST_CHECK(local.allows((const sockaddr*)&mappedPrivate, sizeof(mappedPrivate)));
    MOSAIC_TEST_CHECK(!local.allows((const sockaddr*)&global6, sizeof(global6)));
    MOSAIC_TEST_CHECK(internet.allows((const sockaddr*)&global6, sizeof(global6)));

    return 0;
}
