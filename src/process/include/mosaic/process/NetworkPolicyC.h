/*
 * Mosaic — guest network policy C bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: C ABI used by the libSystem network compatibility interposer.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#pragma once

#include <sys/socket.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Returns non-zero when the current guest network policy permits the socket
/// address. The policy is selected through MOSAIC_NETWORK_ACCESS and defaults
/// to `internet` for backwards-compatible application behavior.
int mosaic_network_sockaddr_allowed(const struct sockaddr* address,
                                    socklen_t length,
                                    int binding);

/// Returns one of: none, loopback, local, internet.
const char* mosaic_network_access_name(void);

#ifdef __cplusplus
}
#endif
