/*
 * Mosaic — Hosted WebKit AppKit-window ownership adapter
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: binds a guest WKWebView facade to the existing AppKit NSWindow
 * identity that is already published into Mosaic WindowServer. The WebView is
 * a child presentation attachment, never a second top-level window model.
 * Changelog:
 * - 2026-09-01: initial owner-window publication for shared native-child presentation.
 */

#import <objc/runtime.h>

static char MosaicHostedWebViewOwnerWindowIDKey;

@interface WKWebView (MosaicWindowServerOwnership)
- (void)mosaicPublishWindowOwnership;
@end

@implementation WKWebView (MosaicWindowServerOwnership)
- (void)mosaicPublishWindowOwnership {
    if (self.mosaicWebViewID.length == 0) return;
    id ownerWindow = [self window];
    if (ownerWindow == nil) return;

    const uint64_t ownerWindowID =
        (uint64_t)(uintptr_t)(__bridge void*)ownerWindow;
    if (ownerWindowID == 0) return;

    NSNumber* previous = objc_getAssociatedObject(self, &MosaicHostedWebViewOwnerWindowIDKey);
    if (previous != nil && previous.unsignedLongLongValue == ownerWindowID) return;
    objc_setAssociatedObject(self, &MosaicHostedWebViewOwnerWindowIDKey,
                             @(ownerWindowID), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    MosaicHostedWebViewPublish(@{
        @"op": @"setOwnerWindow",
        @"id": self.mosaicWebViewID,
        @"ownerWindowID": @(ownerWindowID),
    });
}
@end
