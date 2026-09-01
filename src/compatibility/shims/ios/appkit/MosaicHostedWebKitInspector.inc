/*
 * Mosaic — hosted WebKit inspector compatibility
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: provides the private macOS WKWebView _inspector object shape used by
 *         Wry's optional in-window devtools commands. iPadOS has no equivalent
 *         inspector window, so show/close fail closed while public inspectable
 *         remains forwarded to native WebKit for Safari Web Inspector.
 *
 * Changelog:
 * - 2026-08-31: avoid unrecognized-selector crashes for optional Wry devtools.
 */

@interface MOSAICHostedWebInspectorProxy : NSObject
- (void)show;
- (void)close;
- (BOOL)isVisible;
@end

@implementation MOSAICHostedWebInspectorProxy
- (void)show {}
- (void)close {}
- (BOOL)isVisible { return NO; }
@end

static char MosaicHostedInspectorProxyKey;

@interface WKWebView (MosaicHostedInspector)
- (id)_inspector;
@end

@implementation WKWebView (MosaicHostedInspector)
- (id)_inspector {
    MOSAICHostedWebInspectorProxy* proxy =
        objc_getAssociatedObject(self, &MosaicHostedInspectorProxyKey);
    if (proxy == nil) {
        proxy = [MOSAICHostedWebInspectorProxy new];
        objc_setAssociatedObject(self, &MosaicHostedInspectorProxyKey, proxy,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return proxy;
}
@end
