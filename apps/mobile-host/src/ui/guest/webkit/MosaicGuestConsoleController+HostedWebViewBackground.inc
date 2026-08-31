/*
 * Mosaic — hosted native WebKit background provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: applies reviewed background properties to the real iPadOS WKWebView.
 *         The guest sends only RGBA and boolean values; arbitrary KVC never
 *         crosses the runner boundary through this provider.
 *
 * Changelog:
 * - 2026-08-31: add native under-page color and transparency forwarding.
 */

#include <math.h>

static UIColor* MosaicHostedNativeColorFromRecord(NSDictionary* record) {
    if (![record isKindOfClass:NSDictionary.class]) return nil;
    if ([record[@"clear"] boolValue]) return nil;
    double red = [record[@"red"] doubleValue];
    double green = [record[@"green"] doubleValue];
    double blue = [record[@"blue"] doubleValue];
    double alpha = [record[@"alpha"] doubleValue];
    if (!isfinite(red) || !isfinite(green) || !isfinite(blue) || !isfinite(alpha)) return nil;
    return [UIColor colorWithRed:(CGFloat)MAX(0.0, MIN(1.0, red))
                           green:(CGFloat)MAX(0.0, MIN(1.0, green))
                            blue:(CGFloat)MAX(0.0, MIN(1.0, blue))
                           alpha:(CGFloat)MAX(0.0, MIN(1.0, alpha))];
}

static void MosaicHostedApplyDrawsBackground(MOSAICHostedWebViewState* state, BOOL value) {
    if (state.webView == nil) return;
    // Newer WebKit builds understand the desktop-style private backing key.
    // Keep it allowlisted and exception-contained rather than forwarding KVC.
    @try { [state.webView setValue:@(value) forKey:@"drawsBackground"]; }
    @catch (__unused NSException* exception) {}

    // UIKit's transparent WKWebView contract is the authoritative fallback on
    // iPadOS when the WebKit build does not expose drawsBackground directly.
    state.webView.opaque = value;
    if (!value) {
        state.webView.backgroundColor = UIColor.clearColor;
        id scrollView = MosaicHostedSend0(state.webView, "scrollView");
        if ([scrollView isKindOfClass:UIScrollView.class]) {
            ((UIScrollView*)scrollView).backgroundColor = UIColor.clearColor;
        }
    }
}

@interface MOSAICHostedWebViewManager (MosaicHostedBackgroundProvider)
- (void)mosaic_backgroundHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedBackgroundProvider)
- (void)mosaic_backgroundHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    if (![op isEqualToString:@"setUnderPageBackgroundColor"] &&
        ![op isEqualToString:@"setDrawsBackground"]) {
        [self mosaic_backgroundHandleRecord:record];
        return;
    }

    MOSAICHostedWebViewState* state = [self stateForRecord:record];
    NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class]
        ? record[@"inputKey"] : nil;
    if (state == nil || inputKey.length == 0 ||
        ![inputKey isEqualToString:state.inputKey] || state.webView == nil) return;

    if ([op isEqualToString:@"setDrawsBackground"]) {
        MosaicHostedApplyDrawsBackground(state, [record[@"value"] boolValue]);
        return;
    }

    NSDictionary* colorRecord = [record[@"color"] isKindOfClass:NSDictionary.class]
        ? record[@"color"] : nil;
    if (colorRecord == nil) return;
    UIColor* color = MosaicHostedNativeColorFromRecord(colorRecord);
    BOOL clear = [colorRecord[@"clear"] boolValue];
    SEL selector = sel_registerName("setUnderPageBackgroundColor:");
    if ([state.webView respondsToSelector:selector]) {
        ((void (*)(id, SEL, id))objc_msgSend)(state.webView, selector, clear ? nil : color);
        return;
    }

    // Older iOS WebKit builds do not expose the under-page property. Preserve
    // the nearest native UIKit semantics instead of fabricating guest state.
    state.webView.backgroundColor = clear ? UIColor.clearColor : color;
}
@end

__attribute__((constructor))
static void MosaicHostedInstallBackgroundProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(
        managerClass, @selector(mosaic_backgroundHandleRecord:));
    if (current != NULL && replacement != NULL)
        method_exchangeImplementations(current, replacement);
}
