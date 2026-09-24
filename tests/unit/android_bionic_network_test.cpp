/*
 * Mosaic — Android bionic socket contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Drives a loopback connection entirely through the provided entry points
 *         and verifies that the option and hint translation reaches the host API
 *         with the meaning the guest asked for.
 * Changelog:
 * - 2026-09-18: initial socket contract.
 */
#include <mosaic/android/AndroidBionicABI.h>

#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

void* symbol(const char* name) {
    return mosaic::android::resolveAndroidBionicSymbol("libc.so", name);
}

struct GuestSocketAddress {
    uint16_t family;
    uint16_t port;
    uint32_t address;
    unsigned char padding[8];
};

}  // namespace

int main() {
    using namespace mosaic::android;

    const auto createSocket =
        reinterpret_cast<int (*)(int, int, int)>(symbol("socket"));
    const auto bindSocket =
        reinterpret_cast<int (*)(int, const void*, unsigned int)>(symbol("bind"));
    const auto listenSocket = reinterpret_cast<int (*)(int, int)>(symbol("listen"));
    const auto acceptSocket =
        reinterpret_cast<int (*)(int, void*, unsigned int*)>(symbol("accept"));
    const auto connectSocket =
        reinterpret_cast<int (*)(int, const void*, unsigned int)>(symbol("connect"));
    const auto sendOnSocket =
        reinterpret_cast<long (*)(int, const void*, unsigned long, int)>(symbol("send"));
    const auto receiveOnSocket =
        reinterpret_cast<long (*)(int, void*, unsigned long, int)>(symbol("recv"));
    const auto socketName =
        reinterpret_cast<int (*)(int, void*, unsigned int*)>(symbol("getsockname"));
    const auto setSocketOption =
        reinterpret_cast<int (*)(int, int, int, const void*, unsigned int)>(symbol("setsockopt"));
    const auto pollDescriptors =
        reinterpret_cast<int (*)(void*, unsigned long, int)>(symbol("poll"));
    const auto resolveAddress =
        reinterpret_cast<int (*)(const char*, const char*, const void*, void**)>(symbol("getaddrinfo"));
    const auto releaseAddressInfo = reinterpret_cast<void (*)(void*)>(symbol("freeaddrinfo"));
    const auto parseAddress =
        reinterpret_cast<int (*)(int, const char*, void*)>(symbol("inet_pton"));
    const auto formatAddress =
        reinterpret_cast<const char* (*)(int, const void*, char*, unsigned int)>(symbol("inet_ntop"));
    const auto hostName = reinterpret_cast<int (*)(char*, unsigned long)>(symbol("gethostname"));
    const auto interfaceIndex =
        reinterpret_cast<unsigned int (*)(const char*)>(symbol("if_nametoindex"));
    assert(createSocket && bindSocket && listenSocket && acceptSocket && connectSocket);
    assert(sendOnSocket && receiveOnSocket && socketName && setSocketOption);
    assert(pollDescriptors && resolveAddress && releaseAddressInfo && parseAddress);
    assert(formatAddress && hostName && interfaceIndex);

    // A listener on an ephemeral loopback port.
    const int listener = createSocket(2 /* AF_INET */, 1 /* SOCK_STREAM */, 0);
    assert(listener >= 0);
    int reuse = 1;
    // The guest asks with the Linux numbers: level 1, option 2 is SO_REUSEADDR.
    assert(setSocketOption(listener, 1, 2, &reuse, sizeof(reuse)) == 0);
    // The host must observe the request it means.
    int observed = 0;
    socklen_t observedLength = sizeof(observed);
    assert(getsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &observed, &observedLength) == 0);
    assert(observed != 0);

    GuestSocketAddress address{};
    address.family = 2;
    address.port = 0;
    address.address = htonl(0x7f000001u);
    assert(bindSocket(listener, &address, sizeof(address)) == 0);
    assert(listenSocket(listener, 4) == 0);

    GuestSocketAddress bound{};
    unsigned int boundLength = sizeof(bound);
    assert(socketName(listener, &bound, &boundLength) == 0);
    assert(boundLength == sizeof(bound));
    const unsigned int port = ntohs(bound.port);
    assert(port != 0);
    assert(bound.address == htonl(0x7f000001u));

    const int client = createSocket(2, 1, 0);
    assert(client >= 0);
    assert(connectSocket(client, &bound, sizeof(bound)) == 0);

    GuestSocketAddress peer{};
    unsigned int peerLength = sizeof(peer);
    const int server = acceptSocket(listener, &peer, &peerLength);
    assert(server >= 0);
    assert(peerLength == sizeof(peer));

    // Data travels both ways.
    const std::string request = "mosaic";
    assert(sendOnSocket(client, request.data(), request.size(), 0) ==
           static_cast<long>(request.size()));
    char buffer[16] = {};
    assert(receiveOnSocket(server, buffer, sizeof(buffer), 0) ==
           static_cast<long>(request.size()));
    assert(std::strcmp(buffer, "mosaic") == 0);
    assert(sendOnSocket(server, "ok", 2, 0) == 2);
    std::memset(buffer, 0, sizeof(buffer));
    assert(receiveOnSocket(client, buffer, sizeof(buffer), 0) == 2);
    assert(std::strcmp(buffer, "ok") == 0);

    // poll sees the readable descriptor.
    struct pollfd descriptor {};
    descriptor.fd = server;
    descriptor.events = 1 /* POLLIN */;
    assert(pollDescriptors(&descriptor, 1, 0) == 0);
    assert(sendOnSocket(client, "x", 1, 0) == 1);
    assert(pollDescriptors(&descriptor, 1, 200) == 1);
    assert((descriptor.revents & 1) != 0);

    // Address resolution returns the layout the guest expects.
    void* resolved = nullptr;
    assert(resolveAddress("127.0.0.1", "80", nullptr, &resolved) == 0);
    assert(resolved != nullptr);
    auto* first = static_cast<GuestSocketAddress**>(resolved);
    auto* info = reinterpret_cast<struct addrinfo*>(resolved);
    assert(info->ai_family == 2);
    assert(info->ai_addr != nullptr);
    assert(info->ai_addrlen == sizeof(GuestSocketAddress));
    const auto* resolvedAddress = reinterpret_cast<const GuestSocketAddress*>(info->ai_addr);
    assert(ntohs(resolvedAddress->port) == 80);
    assert(resolvedAddress->address == htonl(0x7f000001u));
    releaseAddressInfo(resolved);
    (void)first;

    unsigned char packed[4] = {};
    assert(parseAddress(2, "10.1.2.3", packed) == 1);
    char text[32] = {};
    assert(formatAddress(2, packed, text, sizeof(text)) != nullptr);
    assert(std::strcmp(text, "10.1.2.3") == 0);

    char name[256] = {};
    assert(hostName(name, sizeof(name)) == 0);
    assert(name[0] != '\0');
    assert(interfaceIndex("lo0") > 0);

    close(client);
    close(server);
    close(listener);
    return 0;
}
