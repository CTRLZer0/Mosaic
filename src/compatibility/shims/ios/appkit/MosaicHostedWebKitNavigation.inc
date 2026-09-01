/*
 * Mosaic — hosted WebKit navigation-state bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: adds generic WKWebView loading/progress state, stopLoading and the
 *         provisional-start/redirect delegate callbacks used by native WebKit
 *         applications beyond Wry/Tauri.
 * Changelog:
 * - 2026-08-31: initial loading/progress/provisional navigation surface.
 */

static char MosaicHostedLoadingKey;
static char MosaicHostedEstimatedProgressKey;

@interface WKWebView (MosaicHostedNavigationState)
@property(nonatomic, readonly, getter=isLoading) BOOL loading;
@property(nonatomic, readonly) double estimatedProgress;
- (void)stopLoading;
@end

@implementation WKWebView (MosaicHostedNavigationState)
- (BOOL)isLoading { return [objc_getAssociatedObject(self, &MosaicHostedLoadingKey) boolValue]; }
- (double)estimatedProgress {
    NSNumber* value = objc_getAssociatedObject(self, &MosaicHostedEstimatedProgressKey);
    return value != nil ? value.doubleValue : 0.0;
}
- (void)stopLoading {
    if (self.mosaicWebViewID.length > 0)
        MosaicHostedWebViewPublish(@{ @"op": @"stopLoading", @"id": self.mosaicWebViewID });
}
@end

static void MosaicHostedApplyLoadingState(WKWebView* webView, NSDictionary* payload) {
    if (payload[@"loading"] != nil) {
        BOOL old = webView.isLoading;
        BOOL value = [payload[@"loading"] boolValue];
        if (old != value) {
            [webView willChangeValueForKey:@"loading"];
            objc_setAssociatedObject(webView, &MosaicHostedLoadingKey, @(value),
                                     OBJC_ASSOCIATION_RETAIN_NONATOMIC);
            [webView didChangeValueForKey:@"loading"];
        }
    }
    if ([payload[@"estimatedProgress"] respondsToSelector:@selector(doubleValue)]) {
        double old = webView.estimatedProgress;
        double value = [payload[@"estimatedProgress"] doubleValue];
        if (fabs(old - value) > 0.000001) {
            [webView willChangeValueForKey:@"estimatedProgress"];
            objc_setAssociatedObject(webView, &MosaicHostedEstimatedProgressKey, @(value),
                                     OBJC_ASSOCIATION_RETAIN_NONATOMIC);
            [webView didChangeValueForKey:@"estimatedProgress"];
        }
    }
}

static BOOL MosaicHostedHandleNavigationStatePayload(NSDictionary* payload) {
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    BOOL loadingState = [kind isEqualToString:@"webViewLoadingState"];
    BOOL navigationEvent = [kind isEqualToString:@"webViewNavigationEvent"];
    if (!loadingState && !navigationEvent) return NO;
    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : nil;
    if (expectedKey.length == 0 || suppliedKey.length == 0 ||
        ![suppliedKey isEqualToString:expectedKey]) return YES;
    WKWebView* webView = MosaicHostedWeakWebViewLookup(payload);
    if (webView == nil) return YES;
    MosaicHostedApplyLoadingState(webView, payload);
    if (loadingState) return YES;

    NSString* event = [payload[@"event"] isKindOfClass:NSString.class] ? payload[@"event"] : nil;
    id delegate = webView.navigationDelegate;
    if ([event isEqualToString:@"start"]) {
        SEL selector = sel_registerName("webView:didStartProvisionalNavigation:");
        if ([delegate respondsToSelector:selector])
            ((void (*)(id, SEL, id, id))objc_msgSend)(delegate, selector, webView, [WKNavigation new]);
        return YES;
    }
    if ([event isEqualToString:@"redirect"]) {
        SEL selector = sel_registerName("webView:didReceiveServerRedirectForProvisionalNavigation:");
        if ([delegate respondsToSelector:selector])
            ((void (*)(id, SEL, id, id))objc_msgSend)(delegate, selector, webView, [WKNavigation new]);
        return YES;
    }
    if ([event isEqualToString:@"provisionalFail"]) {
        NSString* message = [payload[@"error"] isKindOfClass:NSString.class]
            ? payload[@"error"] : @"provisional navigation failed";
        NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:51
            userInfo:@{NSLocalizedDescriptionKey: message}];
        SEL selector = sel_registerName("webView:didFailProvisionalNavigation:withError:");
        if ([delegate respondsToSelector:selector])
            ((void (*)(id, SEL, id, id, id))objc_msgSend)(delegate, selector,
                                                          webView, [WKNavigation new], error);
        return YES;
    }
    return NO;
}

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (MosaicHostedHandleNavigationStatePayload(payload)) return YES;
    return MosaicHostedWebViewHandleControlPayloadAuthentication(payload);
}
