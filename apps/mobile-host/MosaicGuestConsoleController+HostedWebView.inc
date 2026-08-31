/*
 * Mosaic — hosted native WebKit provider composition
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: composes the baseline native WKWebView host with Rust/Wry lifecycle,
 *         navigation/state, native data-store and deterministic pre-init
 *         configuration handling.
 */

#include "MosaicGuestConsoleController+HostedWebViewCore.inc"
#include "MosaicGuestConsoleController+HostedWebViewEdgeCases.inc"
#include "MosaicGuestConsoleController+HostedWebViewCookies.inc"
#include "MosaicGuestConsoleController+HostedWebViewConfiguration.inc"
