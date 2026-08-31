/*
 * Mosaic — hosted native WebKit autoresizing provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: applies the reviewed desktop autoresizing mask to the real native
 *         WKWebView. AppKit and UIKit share the six low autoresizing-mask bits.
 *
 * Changelog:
 * - 2026-08-31: add native autoresizingMask forwarding.
 */

@interface MOSAICHostedWebViewManager (MosaicHostedAutoresizingProvider)
- (void)mosaic_autoresizingHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedAutoresizingProvider)
- (void)mosaic_autoresizingHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    if (![op isEqualToString:@"setAutoresizingMask"]) {
        [self mosaic_autoresizingHandleRecord:record];
        return;
    }

    MOSAICHostedWebViewState* state = [self stateForRecord:record];
    NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class]
        ? record[@"inputKey"] : nil;
    if (state == nil || inputKey.length == 0 ||
        ![inputKey isEqualToString:state.inputKey] || state.webView == nil) return;

    NSUInteger mask = [record[@"value"] unsignedIntegerValue] & 0x3Fu;
    state.webView.autoresizingMask = (UIViewAutoresizing)mask;
}
@end

__attribute__((constructor))
static void MosaicHostedInstallAutoresizingProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(
        managerClass, @selector(mosaic_autoresizingHandleRecord:));
    if (current != NULL && replacement != NULL)
        method_exchangeImplementations(current, replacement);
}
