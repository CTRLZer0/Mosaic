/*
 * Mosaic — guest network policy.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: typed C++ wrapper around the allocation-free C socket classifier.
 * Changelog:
 * - 2026-08-29: share the exact classifier with the libSystem compatibility shim.
 * - 2026-08-29: initial implementation.
 */
#include <mosaic/process/NetworkPolicy.h>
#include <mosaic/process/NetworkPolicyC.h>

#include <string>

namespace mosaic::process {

NetworkAccess networkAccessFromString(std::string_view value) noexcept {
    const std::string storage(value);
    return static_cast<NetworkAccess>(mosaic_network_access_from_string(storage.c_str()));
}

const char* networkAccessName(NetworkAccess access) noexcept {
    return mosaic_network_access_string(static_cast<int>(access));
}

NetworkAddressScope classifyNetworkAddress(const sockaddr* address,
                                           socklen_t length) noexcept {
    return static_cast<NetworkAddressScope>(
        mosaic_network_classify_sockaddr(address, length));
}

bool NetworkPolicy::allows(const sockaddr* address, socklen_t length,
                           bool binding) const noexcept {
    return mosaic_network_sockaddr_allowed_for_access(
        static_cast<int>(access_), address, length, binding ? 1 : 0) != 0;
}

}  // namespace mosaic::process
