/*
 * Mosaic — hosted WebKit guest facade composition
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: composes the baseline hosted WebKit ABI with Rust/Wry lifecycle,
 *         native data-store, deterministic creation-configuration and
 *         blocking-run-loop contracts.
 */

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadCore
#include "MosaicHostedWebKitCore.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadEdgeCases
#include "MosaicHostedWebKitEdgeCases.inc"
#undef MosaicHostedWebViewHandleControlPayload

#include "MosaicHostedWebKitCookies.inc"
#include "MosaicHostedWebKitConfiguration.inc"
#include "MosaicRustBlockingRunLoop.inc"
