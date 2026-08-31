/*
 * Mosaic — hosted WebKit guest facade composition
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: composes the desktop WebKit ABI over Mosaic's single native iPadOS
 *         WKWebView provider. Rust/Wry is one consumer; Objective-C, Swift,
 *         C++, legacy WebView and other system-WebKit wrappers share it.
 */

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadCore
#include "MosaicHostedWebKitCore.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadEdgeCases
#include "MosaicHostedWebKitEdgeCases.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadCookies
#include "MosaicHostedWebKitCookies.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadUIDelegate
#include "MosaicHostedWebKitUIDelegate.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadModernJavaScript
#include "MosaicHostedWebKitModernJavaScript.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadDownloads
#include "MosaicHostedWebKitDownloads.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadDownloadResume
#include "MosaicHostedWebKitDownloadResume.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadAuthentication
#include "MosaicHostedWebKitAuthentication.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadNavigation
#include "MosaicHostedWebKitNavigation.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadArtifacts
#include "MosaicHostedWebKitArtifacts.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadFileUpload
#include "MosaicHostedWebKitFileUpload.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadFind
#include "MosaicHostedWebKitFind.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadContentRules
#include "MosaicHostedWebKitContentRules.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadCookieAdvanced
#include "MosaicHostedWebKitCookieAdvanced.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadWebsiteData
#include "MosaicHostedWebKitWebsiteData.inc"
#undef MosaicHostedWebViewHandleControlPayload

#include "MosaicHostedWebKitSharedDataStore.inc"
#include "MosaicHostedWebKitProcessPool.inc"
#include "MosaicLegacyWebKitAdapter.inc"
#include "MosaicHostedWebKitConfiguration.inc"

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadNewWindows
#include "MosaicHostedWebKitNewWindows.inc"
#undef MosaicHostedWebViewHandleControlPayload

// Frame snapshots wrap the complete control chain, including synchronous
// new-window callbacks, and deliberately provide the one unrenamed entry point
// consumed by MosaicAppKitInput.m. Keep Configuration -> NewWindows -> Ordering
// source order intact because those modules chain the same WKWebView initializer.
#include "MosaicHostedWebKitFrameSnapshots.inc"

#include "MosaicHostedWebKitOrdering.inc"
#include "MosaicRustBlockingRunLoop.inc"
