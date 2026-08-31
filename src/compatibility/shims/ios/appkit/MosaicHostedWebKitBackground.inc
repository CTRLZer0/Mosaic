/*
 * Mosaic — hosted WebKit background compatibility
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: forwards the public desktop WKWebView under-page background surface
 *         as reviewed RGBA values. NSColor remains the guest-side AppKit color
 *         representation; the host reconstructs a native UIColor.
 *
 * Changelog:
 * - 2026-08-31: add typed underPageBackgroundColor forwarding.
 */

#import <objc/message.h>
#import <objc/runtime.h>
#include <math.h>

static char MosaicHostedUnderPageBackgroundColorKey;

static BOOL MosaicHostedColorComponent(id color, const char* selectorName, CGFloat* value) {
    if (color == nil || value == NULL) return NO;
    SEL selector = sel_registerName(selectorName);
    if (![color respondsToSelector:selector]) return NO;
    *value = ((CGFloat (*)(id, SEL))objc_msgSend)(color, selector);
    return isfinite(*value);
}

static NSDictionary* MosaicHostedColorPayload(id color) {
    if (color == nil) return @{ @"clear": @YES };
    CGFloat red = 0.0, green = 0.0, blue = 0.0, alpha = 1.0;
    if (!MosaicHostedColorComponent(color, "redComponent", &red) ||
        !MosaicHostedColorComponent(color, "greenComponent", &green) ||
        !MosaicHostedColorComponent(color, "blueComponent", &blue) ||
        !MosaicHostedColorComponent(color, "alphaComponent", &alpha)) return nil;
    return @{
        @"red": @(MAX(0.0, MIN(1.0, red))),
        @"green": @(MAX(0.0, MIN(1.0, green))),
        @"blue": @(MAX(0.0, MIN(1.0, blue))),
        @"alpha": @(MAX(0.0, MIN(1.0, alpha))),
    };
}

@interface WKWebView (MosaicHostedBackground)
- (void)mosaic_setUnderPageBackgroundColor:(id)color;
- (id)underPageBackgroundColor;
@end

@implementation WKWebView (MosaicHostedBackground)
- (void)mosaic_setUnderPageBackgroundColor:(id)color {
    NSDictionary* payload = MosaicHostedColorPayload(color);
    if (payload == nil || self.mosaicWebViewID.length == 0) return;
    objc_setAssociatedObject(self, &MosaicHostedUnderPageBackgroundColorKey, color,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    MosaicHostedWebViewPublish(@{
        @"op": @"setUnderPageBackgroundColor",
        @"id": self.mosaicWebViewID,
        @"color": payload,
    });
}

- (id)underPageBackgroundColor {
    return objc_getAssociatedObject(self, &MosaicHostedUnderPageBackgroundColorKey);
}
@end

__attribute__((constructor))
static void MosaicHostedInstallBackgroundContracts(void) {
    Class webViewClass = NSClassFromString(@"WKWebView");
    if (webViewClass == Nil) return;
    MosaicHostedInstallExchange(
        webViewClass,
        sel_registerName("setUnderPageBackgroundColor:"),
        @selector(mosaic_setUnderPageBackgroundColor:));
}
