/*
 * Mosaic — guest network policy.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: allocation-free address classification for guest network access.
 * Changelog:
 * - 2026-08-29: initial loopback/LAN/internet policy model.
 */
#pragma once

#include <cstdint>
#include <string_view>

#include <sys/socket.h>

namespace mosaic::process {

enum class NetworkAccess : uint8_t {
    None = 0,
    Loopback,
    LocalNetwork,
    Internet,
};

enum class NetworkAddressScope : uint8_t {
    Unspecified = 0,
    Loopback,
    LocalNetwork,
    Internet,
    Other,
};

NetworkAccess networkAccessFromString(std::string_view value) noexcept;
const char* networkAccessName(NetworkAccess access) noexcept;
NetworkAddressScope classifyNetworkAddress(const sockaddr* address,
                                           socklen_t length) noexcept;

/// Policy applied at guest socket boundaries. It deliberately does not emulate
/// TCP/IP: permitted traffic remains on Apple's native socket/CFNetwork stack.
/// Unix-domain and unknown address families are left to the host OS sandbox;
/// this policy only scopes IP connectivity.
class NetworkPolicy final {
public:
    explicit NetworkPolicy(NetworkAccess access = NetworkAccess::Internet) noexcept
        : access_(access) {}

    NetworkAccess access() const noexcept { return access_; }

    /// `binding` changes how wildcard addresses are interpreted. Binding to a
    /// wildcard interface is allowed for LocalNetwork/Internet but never for a
    /// loopback-only guest.
    bool allows(const sockaddr* address, socklen_t length,
                bool binding = false) const noexcept;

private:
    NetworkAccess access_;
};

}  // namespace mosaic::process
