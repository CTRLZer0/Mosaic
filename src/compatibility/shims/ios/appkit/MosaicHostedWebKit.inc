/*
 * Mosaic — hosted WebKit guest facade composition
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: composes the desktop WebKit ABI over Mosaic's single native iPadOS
 *         WKWebView provider. Rust/Wry is one consumer; Objective-C, Swift,
 *         C++, legacy WebView and other system-WebKit wrappers share it.
 * Changelog:
 * - 2026-09-01: bind WKWebView child ownership to the shared AppKit/WindowServer identity.
 * - 2026-09-01: publish AppKit top-level metadata through the shared WindowServer protocol.
 * - 2026-08-31: add one generation-lease gate before the composed callback chain.
 */

#include "MosaicAppKitWindowServerBridge.inc"
#include "MosaicAppKitModernColor.inc"

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadCore
#include "MosaicHostedWebKitCore.inc"
#undef MosaicHostedWebViewHandleControlPayload

// WKWebView is declared by the core facade above. Ownership is resolved only
// after NSWindow has attached its content view, so Wry/AppKit construction order
// never becomes a timing heuristic in the host presenter.
#include "MosaicHostedWebKitWindowOwnership.inc"

static BOOL MosaicHostedWebViewPayloadMatchesCurrentLease(NSDictionary* payload) {
    if (![payload isKindOfClass:NSDictionary.class]) return NO;
    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : nil;
    return expectedKey.length > 0 && suppliedKey.length > 0 &&
           [suppliedKey isEqualToString:expectedKey];
}

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadEdgeCases
#include "MosaicHostedWebKitEdgeCases.inc"
#undef MosaicHostedWebViewHandleControlPayload

#include "MosaicHostedWebKitBackground.inc"
#include "MosaicHostedWebKitAutoresizing.inc"
#include "MosaicHostedWebKitInspector.inc"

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

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadNewWindows
#include "MosaicHostedWebKitNewWindows.inc"
#undef MosaicHostedWebViewHandleControlPayload

#define MosaicHostedWebViewHandleControlPayload MosaicHostedWebViewHandleControlPayloadFrameSnapshots
#include "MosaicHostedWebKitFrameSnapshots.inc"
#undef MosaicHostedWebViewHandleControlPayload

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class]
        ? payload[@"kind"] : nil;
    if (![kind hasPrefix:@"webView"]) {
        return MosaicHostedWebViewHandleControlPayloadFrameSnapshots(payload);
    }
    if (!MosaicHostedWebViewPayloadMatchesCurrentLease(payload)) return YES;
    return MosaicHostedWebViewHandleControlPayloadFrameSnapshots(payload);
}

#include "MosaicHostedWebKitSharedDataStore.inc"
#include "MosaicHostedWebKitProcessPool.inc"
#include "MosaicLegacyWebKitAdapter.inc"
#include "MosaicHostedWebKitConfiguration.inc"
#include "MosaicHostedWebKitOrdering.inc"
#include "MosaicRustBlockingRunLoop.inc"