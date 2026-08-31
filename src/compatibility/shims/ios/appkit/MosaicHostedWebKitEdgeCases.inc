/*
 * Mosaic — hosted WebKit Rust/Wry edge contracts
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: fixes Objective-C/Rust ownership and delegate semantics around the
 *         hosted WebKit facade. The real DOM/rendering/network stack remains
 *         the single native WKWebView in the iPadOS host.
 * Changelog:
 * - 2026-08-31: make guest webview lookup weak, complete Wry navigation hooks,
 *               and expose modern AppKit activation/page-state contracts.
 */

#import <objc/runtime.h>
#include <math.h>

static char MosaicHostedCanGoBackKey;
static char MosaicHostedCanGoForwardKey;
static char MosaicHostedPageZoomKey;
static char MosaicHostedUndefinedValuesKey;

static NSMapTable<NSString*, WKWebView*>* MosaicHostedWeakWebViewRegistry(void) {
    static NSMapTable<NSString*, WKWebView*>* registry;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        registry = [NSMapTable strongToWeakObjectsMapTable];
    });
    return registry;
}

static WKWebView* MosaicHostedWeakWebViewLookup(NSDictionary* payload) {
    NSString* webViewID = [payload[@"id"] isKindOfClass:NSString.class] ? payload[@"id"] : nil;
    if (webViewID.length == 0) return nil;
    @synchronized (MosaicHostedWeakWebViewRegistry()) {
        WKWebView* webView = [MosaicHostedWeakWebViewRegistry() objectForKey:webViewID];
        if (webView == nil) [MosaicHostedWeakWebViewRegistry() removeObjectForKey:webViewID];
        return webView;
    }
}

static void MosaicHostedSetBool(id object, const void* key, BOOL value) {
    objc_setAssociatedObject(object, key, @(value), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

static BOOL MosaicHostedBool(id object, const void* key) {
    return [objc_getAssociatedObject(object, key) boolValue];
}

static void MosaicHostedInstallExchange(Class cls, SEL original, SEL replacement) {
    Method a = class_getInstanceMethod(cls, original);
    Method b = class_getInstanceMethod(cls, replacement);
    if (a != NULL && b != NULL) method_exchangeImplementations(a, b);
}

@interface WKNavigationAction (MosaicHostedRustNavigation)
@property(nonatomic, assign) BOOL shouldPerformDownload;
@end

@implementation WKNavigationAction (MosaicHostedRustNavigation)
- (BOOL)shouldPerformDownload {
    return MosaicHostedBool(self, @selector(shouldPerformDownload));
}
- (void)setShouldPerformDownload:(BOOL)value {
    MosaicHostedSetBool(self, @selector(shouldPerformDownload), value);
}
@end

@interface WKNavigationResponse : NSObject
@property(nonatomic, strong) NSURLResponse* response;
@property(nonatomic, assign) BOOL canShowMIMEType;
@end
@implementation WKNavigationResponse
@end

@interface WKWebView (MosaicHostedRustEdgeCases)
- (instancetype)mosaic_initWithFrame:(CGRect)frame configuration:(WKWebViewConfiguration*)configuration;
- (void)mosaic_dealloc;
- (BOOL)mosaic_canGoBack;
- (BOOL)mosaic_canGoForward;
- (void)setPageZoom:(double)pageZoom;
- (double)pageZoom;
@end

@implementation WKWebView (MosaicHostedRustEdgeCases)
- (instancetype)mosaic_initWithFrame:(CGRect)frame configuration:(WKWebViewConfiguration*)configuration {
    WKWebView* webView = [self mosaic_initWithFrame:frame configuration:configuration];
    if (webView.mosaicWebViewID.length > 0) {
        // The baseline registry is convenient for the first implementation but
        // its strong value creates a retain cycle: dealloc cannot remove an
        // object whose registry entry is what keeps it alive. Move ownership to
        // a strong-key/weak-value map and keep the runner-side object lifetime
        // controlled by Wry/Rust as it is on real Cocoa.
        @synchronized (MosaicHostedWebViewRegistry()) {
            [MosaicHostedWebViewRegistry() removeObjectForKey:webView.mosaicWebViewID];
        }
        @synchronized (MosaicHostedWeakWebViewRegistry()) {
            [MosaicHostedWeakWebViewRegistry() setObject:webView forKey:webView.mosaicWebViewID];
        }
    }
    return webView;
}

- (void)mosaic_dealloc {
    NSString* webViewID = self.mosaicWebViewID;
    if (webViewID.length > 0) {
        @synchronized (MosaicHostedWeakWebViewRegistry()) {
            [MosaicHostedWeakWebViewRegistry() removeObjectForKey:webViewID];
        }
        @synchronized (MosaicHostedWebViewTaskRegistry()) {
            NSMutableArray<NSString*>* stale = [NSMutableArray array];
            [MosaicHostedWebViewTaskRegistry() enumerateKeysAndObjectsUsingBlock:
                ^(NSString* taskID, MOSAICHostedURLSchemeTask* task, BOOL* stop) {
                    (void)stop;
                    if ([task.webViewID isEqualToString:webViewID]) {
                        task.stopped = YES;
                        [stale addObject:taskID];
                    }
                }];
            [MosaicHostedWebViewTaskRegistry() removeObjectsForKeys:stale];
        }
    }
    [self mosaic_dealloc];
}

- (BOOL)mosaic_canGoBack {
    return MosaicHostedBool(self, &MosaicHostedCanGoBackKey);
}
- (BOOL)mosaic_canGoForward {
    return MosaicHostedBool(self, &MosaicHostedCanGoForwardKey);
}

- (void)setPageZoom:(double)pageZoom {
    if (!isfinite(pageZoom) || pageZoom <= 0.0) return;
    objc_setAssociatedObject(self, &MosaicHostedPageZoomKey, @(pageZoom),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    MosaicHostedWebViewPublish(@{
        @"op": @"setPageZoom",
        @"id": self.mosaicWebViewID ?: @"",
        @"value": @(pageZoom),
    });
}
- (double)pageZoom {
    NSNumber* value = objc_getAssociatedObject(self, &MosaicHostedPageZoomKey);
    return value != nil ? value.doubleValue : 1.0;
}

- (void)setValue:(id)value forUndefinedKey:(NSString*)key {
    if (key.length == 0) return;
    NSMutableDictionary* values = objc_getAssociatedObject(self, &MosaicHostedUndefinedValuesKey);
    if (values == nil) {
        values = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(self, &MosaicHostedUndefinedValuesKey, values,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    if (value != nil) values[key] = value;
    else [values removeObjectForKey:key];

    id serializable = value ?: [NSNull null];
    if (![NSJSONSerialization isValidJSONObject:@[serializable]]) {
        serializable = value != nil ? ([value description] ?: @"") : [NSNull null];
    }
    MosaicHostedWebViewPublish(@{
        @"op": @"setWebViewValue",
        @"id": self.mosaicWebViewID ?: @"",
        @"key": key,
        @"value": serializable,
    });
}
- (id)valueForUndefinedKey:(NSString*)key {
    NSDictionary* values = objc_getAssociatedObject(self, &MosaicHostedUndefinedValuesKey);
    return values[key];
}
@end

static void MosaicHostedNSApplicationActivate(id application, SEL selector) {
    (void)selector;
    SEL legacy = sel_registerName("activateIgnoringOtherApps:");
    if ([application respondsToSelector:legacy]) {
        ((void (*)(id, SEL, BOOL))objc_msgSend)(application, legacy, YES);
    }
}

__attribute__((constructor))
static void MosaicHostedInstallRustWebKitContracts(void) {
    Class webViewClass = NSClassFromString(@"WKWebView");
    if (webViewClass != Nil) {
        MosaicHostedInstallExchange(webViewClass,
                                    sel_registerName("initWithFrame:configuration:"),
                                    @selector(mosaic_initWithFrame:configuration:));
        MosaicHostedInstallExchange(webViewClass,
                                    sel_registerName("dealloc"),
                                    @selector(mosaic_dealloc));
        MosaicHostedInstallExchange(webViewClass,
                                    @selector(canGoBack),
                                    @selector(mosaic_canGoBack));
        MosaicHostedInstallExchange(webViewClass,
                                    @selector(canGoForward),
                                    @selector(mosaic_canGoForward));
    }

    // Wry uses -[NSApplication activate] on modern macOS. The existing generic
    // AppKit contract already has activateIgnoringOtherApps:, so add only the
    // modern selector and reuse that state transition instead of inventing a
    // Tauri-specific application path.
    Class applicationClass = NSClassFromString(@"NSApplication");
    if (applicationClass != Nil &&
        class_getInstanceMethod(applicationClass, sel_registerName("activate")) == NULL) {
        class_addMethod(applicationClass, sel_registerName("activate"),
                        (IMP)MosaicHostedNSApplicationActivate, "v@:");
    }
}

static NSURLResponse* MosaicHostedNavigationResponseFromPayload(NSDictionary* payload) {
    NSString* urlString = [payload[@"url"] isKindOfClass:NSString.class] ? payload[@"url"] : nil;
    NSURL* url = urlString.length > 0 ? [NSURL URLWithString:urlString] : nil;
    if (url == nil) url = [NSURL URLWithString:@"about:blank"];
    NSDictionary* headers = [payload[@"headers"] isKindOfClass:NSDictionary.class]
        ? payload[@"headers"] : @{};
    NSInteger status = [payload[@"status"] integerValue];
    if (status > 0) {
        return [[NSHTTPURLResponse alloc] initWithURL:url
                                          statusCode:status
                                         HTTPVersion:@"HTTP/1.1"
                                        headerFields:headers];
    }
    NSString* mime = [payload[@"mime"] isKindOfClass:NSString.class] ? payload[@"mime"] : nil;
    return [[NSURLResponse alloc] initWithURL:url
                                    MIMEType:mime
                       expectedContentLength:-1
                            textEncodingName:nil];
}

static void MosaicHostedApplyStatePayload(WKWebView* webView, NSDictionary* payload) {
    if (payload[@"canGoBack"] != nil)
        MosaicHostedSetBool(webView, &MosaicHostedCanGoBackKey, [payload[@"canGoBack"] boolValue]);
    if (payload[@"canGoForward"] != nil)
        MosaicHostedSetBool(webView, &MosaicHostedCanGoForwardKey, [payload[@"canGoForward"] boolValue]);
    NSString* title = [payload[@"title"] isKindOfClass:NSString.class] ? payload[@"title"] : nil;
    if (title != nil) webView.title = title;
    NSString* url = [payload[@"url"] isKindOfClass:NSString.class] ? payload[@"url"] : nil;
    if (url.length > 0) webView.URL = [NSURL URLWithString:url];
}

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (![payload isKindOfClass:NSDictionary.class]) return NO;
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    if (![kind hasPrefix:@"webView"]) return NO;

    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : expectedKey;
    if (suppliedKey.length > 0 && ![suppliedKey isEqualToString:expectedKey]) return YES;

    WKWebView* webView = MosaicHostedWeakWebViewLookup(payload);
    if (webView == nil) return YES;

    if ([kind isEqualToString:@"webViewScriptMessage"]) {
        NSString* name = [payload[@"name"] isKindOfClass:NSString.class] ? payload[@"name"] : nil;
        id handler = webView.configuration.userContentController.mosaicMessageHandlers[name ?: @""];
        if (handler == nil) return YES;
        WKFrameInfo* frame = [WKFrameInfo new];
        frame.request = MosaicHostedRequestFromPayload(payload) ?:
            [NSURLRequest requestWithURL:webView.URL ?: [NSURL URLWithString:@"about:blank"]];
        WKScriptMessage* message = [WKScriptMessage new];
        message.name = name ?: @"";
        message.body = payload[@"body"] ?: @"";
        message.frameInfo = frame;
        message.webView = webView;
        SEL selector = sel_registerName("userContentController:didReceiveScriptMessage:");
        if ([handler respondsToSelector:selector]) {
            ((void (*)(id, SEL, id, id))objc_msgSend)(handler, selector,
                webView.configuration.userContentController, message);
        }
        return YES;
    }

    if ([kind isEqualToString:@"webViewSchemeRequest"]) {
        NSString* taskID = [payload[@"task"] isKindOfClass:NSString.class] ? payload[@"task"] : nil;
        NSURLRequest* request = MosaicHostedRequestFromPayload(payload);
        NSString* scheme = request.URL.scheme.lowercaseString;
        id handler = webView.configuration.mosaicSchemeHandlers[scheme ?: @""];
        if (taskID.length == 0 || request == nil || handler == nil) return YES;
        MOSAICHostedURLSchemeTask* task = [MOSAICHostedURLSchemeTask new];
        task.taskID = taskID;
        task.webViewID = webView.mosaicWebViewID;
        task.request = request;
        @synchronized (MosaicHostedWebViewTaskRegistry()) {
            MosaicHostedWebViewTaskRegistry()[taskID] = task;
        }
        SEL selector = sel_registerName("webView:startURLSchemeTask:");
        if ([handler respondsToSelector:selector]) {
            ((void (*)(id, SEL, id, id))objc_msgSend)(handler, selector, webView, task);
        } else {
            [task didFailWithError:[NSError errorWithDomain:@"MosaicHostedWebKit" code:1
                userInfo:@{NSLocalizedDescriptionKey:
                    @"custom scheme handler has no startURLSchemeTask selector"}]];
        }
        return YES;
    }

    if ([kind isEqualToString:@"webViewSchemeStop"]) {
        NSString* taskID = [payload[@"task"] isKindOfClass:NSString.class] ? payload[@"task"] : nil;
        MOSAICHostedURLSchemeTask* task = nil;
        @synchronized (MosaicHostedWebViewTaskRegistry()) {
            task = MosaicHostedWebViewTaskRegistry()[taskID ?: @""];
        }
        if (task != nil) {
            task.stopped = YES;
            id handler = webView.configuration.mosaicSchemeHandlers[
                task.request.URL.scheme.lowercaseString ?: @""];
            SEL selector = sel_registerName("webView:stopURLSchemeTask:");
            if ([handler respondsToSelector:selector])
                ((void (*)(id, SEL, id, id))objc_msgSend)(handler, selector, webView, task);
            @synchronized (MosaicHostedWebViewTaskRegistry()) {
                [MosaicHostedWebViewTaskRegistry() removeObjectForKey:taskID];
            }
        }
        return YES;
    }

    if ([kind isEqualToString:@"webViewJavaScriptResult"]) {
        NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class]
            ? payload[@"request"] : nil;
        void (^callback)(id, NSError*) = requestID.length > 0
            ? webView.mosaicEvaluationCallbacks[requestID] : nil;
        if (callback != nil) {
            [webView.mosaicEvaluationCallbacks removeObjectForKey:requestID];
            NSString* errorText = [payload[@"error"] isKindOfClass:NSString.class]
                ? payload[@"error"] : nil;
            NSError* error = errorText.length > 0
                ? [NSError errorWithDomain:@"MosaicHostedWebKit" code:2
                                  userInfo:@{NSLocalizedDescriptionKey: errorText}] : nil;
            id value = payload[@"value"];
            callback(value == [NSNull null] ? nil : value, error);
        }
        return YES;
    }

    if ([kind isEqualToString:@"webViewNavigationPolicy"]) {
        NSString* decisionID = [payload[@"decision"] isKindOfClass:NSString.class]
            ? payload[@"decision"] : nil;
        WKNavigationAction* action = [WKNavigationAction new];
        action.request = MosaicHostedRequestFromPayload(payload);
        action.shouldPerformDownload = [payload[@"shouldPerformDownload"] boolValue];
        void (^decisionHandler)(NSInteger) = ^(NSInteger policy) {
            MosaicHostedWebViewPublish(@{
                @"op": @"navigationDecision",
                @"id": webView.mosaicWebViewID ?: @"",
                @"decision": decisionID ?: @"",
                @"policy": @(policy),
            });
        };
        SEL selector = sel_registerName("webView:decidePolicyForNavigationAction:decisionHandler:");
        id delegate = webView.navigationDelegate;
        if (decisionID.length > 0 && [delegate respondsToSelector:selector])
            ((void (*)(id, SEL, id, id, id))objc_msgSend)(delegate, selector,
                                                          webView, action, decisionHandler);
        else decisionHandler(1);
        return YES;
    }

    if ([kind isEqualToString:@"webViewNavigationResponsePolicy"]) {
        NSString* decisionID = [payload[@"decision"] isKindOfClass:NSString.class]
            ? payload[@"decision"] : nil;
        WKNavigationResponse* response = [WKNavigationResponse new];
        response.response = MosaicHostedNavigationResponseFromPayload(payload);
        response.canShowMIMEType = [payload[@"canShowMIMEType"] boolValue];
        void (^decisionHandler)(NSInteger) = ^(NSInteger policy) {
            MosaicHostedWebViewPublish(@{
                @"op": @"navigationDecision",
                @"id": webView.mosaicWebViewID ?: @"",
                @"decision": decisionID ?: @"",
                @"policy": @(policy),
            });
        };
        SEL selector = sel_registerName("webView:decidePolicyForNavigationResponse:decisionHandler:");
        id delegate = webView.navigationDelegate;
        if (decisionID.length > 0 && [delegate respondsToSelector:selector])
            ((void (*)(id, SEL, id, id, id))objc_msgSend)(delegate, selector,
                                                          webView, response, decisionHandler);
        else decisionHandler(1);
        return YES;
    }

    if ([kind isEqualToString:@"webViewState"] ||
        [kind isEqualToString:@"webViewTitleChanged"]) {
        MosaicHostedApplyStatePayload(webView, payload);
        return YES;
    }

    if ([kind isEqualToString:@"webViewContentProcessTerminated"]) {
        id delegate = webView.navigationDelegate;
        SEL selector = sel_registerName("webViewWebContentProcessDidTerminate:");
        if ([delegate respondsToSelector:selector])
            ((void (*)(id, SEL, id))objc_msgSend)(delegate, selector, webView);
        return YES;
    }

    if ([kind isEqualToString:@"webViewNavigationEvent"]) {
        MosaicHostedApplyStatePayload(webView, payload);
        NSString* event = [payload[@"event"] isKindOfClass:NSString.class]
            ? payload[@"event"] : nil;
        id delegate = webView.navigationDelegate;
        if ([event isEqualToString:@"commit"]) {
            SEL selector = sel_registerName("webView:didCommitNavigation:");
            if ([delegate respondsToSelector:selector])
                ((void (*)(id, SEL, id, id))objc_msgSend)(delegate, selector,
                                                          webView, [WKNavigation new]);
        } else if ([event isEqualToString:@"finish"]) {
            SEL selector = sel_registerName("webView:didFinishNavigation:");
            if ([delegate respondsToSelector:selector])
                ((void (*)(id, SEL, id, id))objc_msgSend)(delegate, selector,
                                                          webView, [WKNavigation new]);
        } else if ([event isEqualToString:@"fail"]) {
            SEL selector = sel_registerName("webView:didFailNavigation:withError:");
            if ([delegate respondsToSelector:selector]) {
                NSString* message = [payload[@"error"] isKindOfClass:NSString.class]
                    ? payload[@"error"] : @"navigation failed";
                NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:3
                    userInfo:@{NSLocalizedDescriptionKey: message}];
                ((void (*)(id, SEL, id, id, id))objc_msgSend)(delegate, selector,
                    webView, [WKNavigation new], error);
            }
        }
        return YES;
    }

    return YES;
}
