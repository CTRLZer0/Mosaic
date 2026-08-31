/*
 * Mosaic — hosted WebKit autoresizing compatibility
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: preserves the desktop NSView autoresizing mask used by WKWebView.
 *         AppKit and UIKit use the same six flexible-margin/size bit positions,
 *         so the reviewed mask can be forwarded directly to the native view.
 *
 * Changelog:
 * - 2026-08-31: forward WKWebView autoresizingMask to the native host view.
 */

#import <objc/runtime.h>

static char MosaicHostedAutoresizingMaskKey;

@interface WKWebView (MosaicHostedAutoresizing)
- (void)mosaic_setAutoresizingMask:(NSUInteger)mask;
- (NSUInteger)autoresizingMask;
@end

@implementation WKWebView (MosaicHostedAutoresizing)
- (void)mosaic_setAutoresizingMask:(NSUInteger)mask {
    // AppKit NSAutoresizingMaskOptions currently occupies the low six bits.
    NSUInteger reviewed = mask & 0x3Fu;
    objc_setAssociatedObject(self, &MosaicHostedAutoresizingMaskKey, @(reviewed),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (self.mosaicWebViewID.length == 0) return;
    MosaicHostedWebViewPublish(@{
        @"op": @"setAutoresizingMask",
        @"id": self.mosaicWebViewID,
        @"value": @(reviewed),
    });
}

- (NSUInteger)autoresizingMask {
    return [objc_getAssociatedObject(self, &MosaicHostedAutoresizingMaskKey) unsignedIntegerValue];
}
@end

__attribute__((constructor))
static void MosaicHostedInstallAutoresizingContracts(void) {
    Class webViewClass = NSClassFromString(@"WKWebView");
    if (webViewClass == Nil) return;
    MosaicHostedInstallExchange(
        webViewClass,
        sel_registerName("setAutoresizingMask:"),
        @selector(mosaic_setAutoresizingMask:));
}
