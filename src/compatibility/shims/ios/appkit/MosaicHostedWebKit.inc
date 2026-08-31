/*
 * Mosaic — hosted WebKit guest facade composition
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: composes the baseline hosted WebKit ABI with Rust/Wry lifetime and
 *         delegate edge-case handling without duplicating the native browser.
 */

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadCore
#include "MosaicHostedWebKitCore.inc"
#undef MosaicHostedWebViewHandleControlPayload

#include "MosaicHostedWebKitEdgeCases.inc"
