/*
 * Mosaic — hosted WebKit UI-delegate bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: forwards asynchronous WKUIDelegate contracts between a desktop
 *         WebKit guest and the one native WKWebView owned by the iPadOS host.
 *         This is framework-level WebKit compatibility, not a Wry/Tauri hook.
 * Changelog:
 * - 2026-08-31: add JavaScript dialog and media-permission delegate forwarding.
 */

#import <objc/message.h>

@interface WKSecurityOrigin (MosaicHostedProperties)
@property(nonatomic, copy) NSString* protocol;
@property(nonatomic, copy) NSString* host;
@property(nonatomic, assign) NSInteger port;
@end

@implementation WKSecurityOrigin (MosaicHostedProperties)
- (NSString*)protocol { return objc_getAssociatedObject(self, @selector(protocol)) ?: @""; }
- (void)setProtocol:(NSString*)value {
    objc_setAssociatedObject(self, @selector(protocol), [value copy], OBJC_ASSOCIATION_COPY_NONATOMIC);
}
- (NSString*)host { return objc_getAssociatedObject(self, @selector(host)) ?: @""; }
- (void)setHost:(NSString*)value {
    objc_setAssociatedObject(self, @selector(host), [value copy], OBJC_ASSOCIATION_COPY_NONATOMIC);
}
- (NSInteger)port { return [objc_getAssociatedObject(self, @selector(port)) integerValue]; }
- (void)setPort:(NSInteger)value {
    objc_setAssociatedObject(self, @selector(port), @(value), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
@end

static WKFrameInfo* MosaicHostedFrameInfoFromUIPayload(NSDictionary* payload, WKWebView* webView) {
    WKFrameInfo* frame = [WKFrameInfo new];
    NSURLRequest* request = MosaicHostedRequestFromPayload(payload);
    if (request == nil) {
        NSURL* fallback = webView.URL ?: [NSURL URLWithString:@"about:blank"];
        request = [NSURLRequest requestWithURL:fallback];
    }
    frame.request = request;
    return frame;
}

static WKSecurityOrigin* MosaicHostedSecurityOriginFromPayload(NSDictionary* payload) {
    WKSecurityOrigin* origin = [WKSecurityOrigin new];
    NSDictionary* record = [payload[@"origin"] isKindOfClass:NSDictionary.class]
        ? payload[@"origin"] : @{};
    origin.protocol = [record[@"protocol"] isKindOfClass:NSString.class] ? record[@"protocol"] : @"";
    origin.host = [record[@"host"] isKindOfClass:NSString.class] ? record[@"host"] : @"";
    origin.port = [record[@"port"] integerValue];
    return origin;
}

static void MosaicHostedPublishUIDecision(WKWebView* webView,
                                          NSString* requestID,
                                          NSString* decisionKind,
                                          id value) {
    if (webView.mosaicWebViewID.length == 0 || requestID.length == 0) return;
    NSMutableDictionary* record = [@{
        @"op": @"uiDecision",
        @"id": webView.mosaicWebViewID,
        @"request": requestID,
        @"decisionKind": decisionKind ?: @"",
    } mutableCopy];
    if (value != nil) {
        id safe = value;
        if (![NSJSONSerialization isValidJSONObject:@[safe]]) safe = [value description] ?: @"";
        record[@"value"] = safe;
    }
    MosaicHostedWebViewPublish(record);
}

static BOOL MosaicHostedHandleUIDelegatePayload(NSDictionary* payload) {
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    if (![kind hasPrefix:@"webViewUI"]) return NO;

    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : nil;
    if (expectedKey.length == 0 || suppliedKey.length == 0 ||
        ![suppliedKey isEqualToString:expectedKey]) return YES;

    WKWebView* webView = MosaicHostedWeakWebViewLookup(payload);
    if (webView == nil) return YES;
    id delegate = webView.UIDelegate;
    NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class]
        ? payload[@"request"] : nil;
    if (requestID.length == 0) return YES;

    WKFrameInfo* frame = MosaicHostedFrameInfoFromUIPayload(payload, webView);

    if ([kind isEqualToString:@"webViewUIJavaScriptAlert"]) {
        SEL selector = sel_registerName(
            "webView:runJavaScriptAlertPanelWithMessage:initiatedByFrame:completionHandler:");
        NSString* message = [payload[@"message"] isKindOfClass:NSString.class] ? payload[@"message"] : @"";
        void (^completion)(void) = ^{ MosaicHostedPublishUIDecision(webView, requestID, @"void", nil); };
        if ([delegate respondsToSelector:selector]) {
            ((void (*)(id, SEL, id, id, id, id))objc_msgSend)(
                delegate, selector, webView, message, frame, [completion copy]);
        } else {
            completion();
        }
        return YES;
    }

    if ([kind isEqualToString:@"webViewUIJavaScriptConfirm"]) {
        SEL selector = sel_registerName(
            "webView:runJavaScriptConfirmPanelWithMessage:initiatedByFrame:completionHandler:");
        NSString* message = [payload[@"message"] isKindOfClass:NSString.class] ? payload[@"message"] : @"";
        void (^completion)(BOOL) = ^(BOOL value) {
            MosaicHostedPublishUIDecision(webView, requestID, @"bool", @(value));
        };
        if ([delegate respondsToSelector:selector]) {
            ((void (*)(id, SEL, id, id, id, id))objc_msgSend)(
                delegate, selector, webView, message, frame, [completion copy]);
        } else {
            completion(NO);
        }
        return YES;
    }

    if ([kind isEqualToString:@"webViewUIJavaScriptPrompt"]) {
        SEL selector = sel_registerName(
            "webView:runJavaScriptTextInputPanelWithPrompt:defaultText:initiatedByFrame:completionHandler:");
        NSString* prompt = [payload[@"prompt"] isKindOfClass:NSString.class] ? payload[@"prompt"] : @"";
        NSString* defaultText = [payload[@"defaultText"] isKindOfClass:NSString.class]
            ? payload[@"defaultText"] : nil;
        void (^completion)(NSString*) = ^(NSString* value) {
            MosaicHostedPublishUIDecision(webView, requestID, @"string", value ?: NSNull.null);
        };
        if ([delegate respondsToSelector:selector]) {
            ((void (*)(id, SEL, id, id, id, id, id))objc_msgSend)(
                delegate, selector, webView, prompt, defaultText, frame, [completion copy]);
        } else {
            completion(nil);
        }
        return YES;
    }

    if ([kind isEqualToString:@"webViewUIMediaPermission"]) {
        SEL selector = sel_registerName(
            "webView:requestMediaCapturePermissionForOrigin:initiatedByFrame:type:decisionHandler:");
        WKSecurityOrigin* origin = MosaicHostedSecurityOriginFromPayload(payload);
        NSInteger captureType = [payload[@"captureType"] integerValue];
        void (^completion)(NSInteger) = ^(NSInteger value) {
            MosaicHostedPublishUIDecision(webView, requestID, @"integer", @(value));
        };
        if ([delegate respondsToSelector:selector]) {
            ((void (*)(id, SEL, id, id, id, NSInteger, id))objc_msgSend)(
                delegate, selector, webView, origin, frame, captureType, [completion copy]);
        } else {
            // WKPermissionDecisionPrompt. Keep system policy authoritative when
            // the guest does not implement a delegate override.
            completion(2);
        }
        return YES;
    }

    return YES;
}

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (MosaicHostedHandleUIDelegatePayload(payload)) return YES;
    return MosaicHostedWebViewHandleControlPayloadCookies(payload);
}
