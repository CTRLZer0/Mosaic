/*
 * Mosaic — guest network policy C bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: environment-selected network policy for C compatibility shims.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#include <mosaic/process/NetworkPolicy.h>
#include <mosaic/process/NetworkPolicyC.h>

#include <cstdlib>

namespace {

mosaic::process::NetworkAccess currentAccess() noexcept {
    const char* value = std::getenv("MOSAIC_NETWORK_ACCESS");
    return mosaic::process::networkAccessFromString(value != nullptr ? value : "internet");
}

}  // namespace

extern "C" int mosaic_network_sockaddr_allowed(const struct sockaddr* address,
                                                socklen_t length,
                                                int binding) {
    const mosaic::process::NetworkPolicy policy(currentAccess());
    return policy.allows(address, length, binding != 0) ? 1 : 0;
}

extern "C" const char* mosaic_network_access_name(void) {
    return mosaic::process::networkAccessName(currentAccess());
}
