/*
 * Mosaic — hosted native WebKit Rust/Wry edge contracts
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: completes native WKWebView delegate/state behavior needed by Wry
 *         while keeping rendering, input, networking and JavaScript entirely
 *         inside the iPadOS WebKit process model.
 * Changelog:
 * - 2026-08-31: add navigation-response policy, title/back-forward state,
 *               page zoom/KVC forwarding and content-process termination.
 */

#include <math.h>

static const void* MosaicHostedTitleObserverKey = &MosaicHostedTitleObserverKey;
static const void* MosaicHostedTitleObserverContext = &MosaicHostedTitleObserverContext;

static BOOL MosaicHostedSendBool0(id target, const char* selectorName) {
    if (target == nil) return NO;
    SEL selector = sel_registerName(selectorName);
    if (![target respondsToSelector:selector]) return NO;
    return ((BOOL (*)(id, SEL))objc_msgSend)(target, selector);
}

static void MosaicHostedSendStateSnapshot(MOSAICHostedWebViewState* state) {
    if (state == nil || state.webView == nil) return;
    NSURL* url = MosaicHostedSend0(state.webView, "URL");
    NSString* title = MosaicHostedSend0(state.webView, "title");
    MosaicHostedSendGuestEvent(state, [@{
        @"kind": @"webViewState",
        @"url": url.absoluteString ?: @"",
        @"title": title ?: @"",
        @"canGoBack": @(MosaicHostedSendBool0(state.webView, "canGoBack")),
        @"canGoForward": @(MosaicHostedSendBool0(state.webView, "canGoForward")),
    } mutableCopy]);
}

@interface MOSAICHostedWebViewManager (MosaicHostedRustEdgeCases)
- (MOSAICHostedWebViewState*)stateForRecord:(NSDictionary*)record;
- (void)mosaic_handleRecord:(NSDictionary*)record;
- (void)mosaic_decideNavigationAction:(id)action
                              handler:(id)handler
                                state:(MOSAICHostedWebViewState*)state;
- (void)mosaic_navigationDidCommit:(id)webView state:(MOSAICHostedWebViewState*)state;
- (void)mosaic_navigationDidFinish:(id)webView state:(MOSAICHostedWebViewState*)state;
- (void)mosaic_navigationDidFail:(id)webView
                           error:(NSError*)error
                           state:(MOSAICHostedWebViewState*)state;
- (void)mosaic_decideNavigationResponse:(id)response
                                 handler:(id)handler
                                   state:(MOSAICHostedWebViewState*)state;
- (void)mosaic_webContentProcessDidTerminateForState:(MOSAICHostedWebViewState*)state;
- (void)mosaic_titleDidChangeForState:(MOSAICHostedWebViewState*)state;
@end

@interface MOSAICHostedNavigationDelegate (MosaicHostedRustEdgeCases)
- (void)mosaic_webView:(id)webView
        decidePolicyForNavigationResponse:(id)response
        decisionHandler:(void (^)(NSInteger))decisionHandler;
- (void)webViewWebContentProcessDidTerminate:(id)webView;
@end

@interface MOSAICHostedTitleObserver : NSObject
@property(nonatomic, weak) MOSAICHostedWebViewManager* manager;
@property(nonatomic, weak) MOSAICHostedWebViewState* state;
@end

@implementation MOSAICHostedTitleObserver
- (void)observeValueForKeyPath:(NSString*)keyPath
                      ofObject:(id)object
                        change:(NSDictionary<NSKeyValueChangeKey, id>*)change
                       context:(void*)context {
    (void)object;
    (void)change;
    if (context == MosaicHostedTitleObserverContext && [keyPath isEqualToString:@"title"]) {
        [self.manager mosaic_titleDidChangeForState:self.state];
        return;
    }
    [super observeValueForKeyPath:keyPath ofObject:object change:change context:context];
}
@end

static void MosaicHostedAttachTitleObserver(MOSAICHostedWebViewManager* manager,
                                            MOSAICHostedWebViewState* state) {
    if (manager == nil || state.webView == nil ||
        objc_getAssociatedObject(state, MosaicHostedTitleObserverKey) != nil) return;
    MOSAICHostedTitleObserver* observer = [MOSAICHostedTitleObserver new];
    observer.manager = manager;
    observer.state = state;
    @try {
        [state.webView addObserver:observer
                        forKeyPath:@"title"
                           options:NSKeyValueObservingOptionInitial | NSKeyValueObservingOptionNew
                           context:(void*)MosaicHostedTitleObserverContext];
        objc_setAssociatedObject(state, MosaicHostedTitleObserverKey, observer,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    } @catch (__unused NSException* exception) {
        // Title KVO is an enhancement. Navigation state still remains usable if
        // a future WebKit implementation stops advertising this observation.
    }
}

static void MosaicHostedDetachTitleObserver(MOSAICHostedWebViewState* state) {
    MOSAICHostedTitleObserver* observer = objc_getAssociatedObject(state, MosaicHostedTitleObserverKey);
    if (observer == nil || state.webView == nil) return;
    @try {
        [state.webView removeObserver:observer
                           forKeyPath:@"title"
                              context:(void*)MosaicHostedTitleObserverContext];
    } @catch (__unused NSException* exception) {}
    objc_setAssociatedObject(state, MosaicHostedTitleObserverKey, nil,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

static void MosaicHostedArmDecisionFallback(MOSAICHostedWebViewState* state,
                                            NSString* decisionID) {
    __weak MOSAICHostedWebViewState* weakState = state;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(750 * NSEC_PER_MSEC)),
                   dispatch_get_main_queue(), ^{
        MOSAICHostedWebViewState* strongState = weakState;
        void (^pending)(NSInteger) = strongState.navigationDecisions[decisionID];
        if (pending == nil) return;
        [strongState.navigationDecisions removeObjectForKey:decisionID];
        pending(1); // Allow only while this exact state/generation is still live.
    });
}

@implementation MOSAICHostedWebViewManager (MosaicHostedRustEdgeCases)

- (void)mosaic_handleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;

    if ([op isEqualToString:@"destroy"]) {
        MOSAICHostedWebViewState* state = [self stateForRecord:record];
        MosaicHostedDetachTitleObserver(state);
        [self mosaic_handleRecord:record];
        return;
    }

    if ([op isEqualToString:@"setPageZoom"] ||
        [op isEqualToString:@"setWebViewValue"]) {
        MOSAICHostedWebViewState* state = [self stateForRecord:record];
        NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class]
            ? record[@"inputKey"] : nil;
        if (state == nil || inputKey.length == 0 || ![inputKey isEqualToString:state.inputKey]) return;

        if ([op isEqualToString:@"setPageZoom"]) {
            double value = [record[@"value"] doubleValue];
            SEL selector = sel_registerName("setPageZoom:");
            if (isfinite(value) && value > 0.0 && [state.webView respondsToSelector:selector]) {
                ((void (*)(id, SEL, double))objc_msgSend)(state.webView, selector, value);
            }
            return;
        }

        NSString* key = [record[@"key"] isKindOfClass:NSString.class] ? record[@"key"] : nil;
        // Wry currently uses this KVC key to make the native WebKit background
        // transparent. Keep this allowlisted instead of forwarding arbitrary
        // private KVC from an untrusted guest into the host process.
        if ([key isEqualToString:@"drawsBackground"]) {
            id value = record[@"value"];
            if (value == [NSNull null]) value = nil;
            @try { [state.webView setValue:value forKey:key]; }
            @catch (__unused NSException* exception) {}
        }
        return;
    }

    [self mosaic_handleRecord:record];

    if ([op isEqualToString:@"create"]) {
        MOSAICHostedWebViewState* state = [self stateForRecord:record];
        if (state != nil) {
            MosaicHostedAttachTitleObserver(self, state);
            MosaicHostedSendStateSnapshot(state);
        }
    }
}

- (void)mosaic_decideNavigationAction:(id)action
                              handler:(id)handler
                                state:(MOSAICHostedWebViewState*)state {
    if (handler == nil || state == nil) return;
    NSURLRequest* request = MosaicHostedSend0(action, "request");
    NSString* decisionID = [NSUUID UUID].UUIDString;
    void (^decision)(NSInteger) = [handler copy];
    state.navigationDecisions[decisionID] = decision;

    NSMutableDictionary* event = [@{
        @"kind": @"webViewNavigationPolicy",
        @"decision": decisionID,
        @"shouldPerformDownload": @(MosaicHostedSendBool0(action, "shouldPerformDownload")),
    } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedRequestPayload(request)];
    if (!MosaicHostedSendGuestEvent(state, event)) {
        [state.navigationDecisions removeObjectForKey:decisionID];
        decision(1);
        return;
    }
    MosaicHostedArmDecisionFallback(state, decisionID);
}

- (void)mosaic_decideNavigationResponse:(id)response
                                 handler:(id)handler
                                   state:(MOSAICHostedWebViewState*)state {
    if (handler == nil || state == nil) return;
    NSString* decisionID = [NSUUID UUID].UUIDString;
    void (^decision)(NSInteger) = [handler copy];
    state.navigationDecisions[decisionID] = decision;

    NSURLResponse* nativeResponse = MosaicHostedSend0(response, "response");
    NSMutableDictionary* event = [@{
        @"kind": @"webViewNavigationResponsePolicy",
        @"decision": decisionID,
        @"url": nativeResponse.URL.absoluteString ?: @"",
        @"mime": nativeResponse.MIMEType ?: @"",
        @"canShowMIMEType": @(MosaicHostedSendBool0(response, "canShowMIMEType")),
    } mutableCopy];
    if ([nativeResponse isKindOfClass:NSHTTPURLResponse.class]) {
        NSHTTPURLResponse* http = (NSHTTPURLResponse*)nativeResponse;
        event[@"status"] = @(http.statusCode);
        if (http.allHeaderFields.count > 0) event[@"headers"] = http.allHeaderFields;
    }

    if (!MosaicHostedSendGuestEvent(state, event)) {
        [state.navigationDecisions removeObjectForKey:decisionID];
        decision(1);
        return;
    }
    MosaicHostedArmDecisionFallback(state, decisionID);
}

- (void)mosaic_navigationDidCommit:(id)webView state:(MOSAICHostedWebViewState*)state {
    [self mosaic_navigationDidCommit:webView state:state];
    MosaicHostedSendStateSnapshot(state);
}

- (void)mosaic_navigationDidFinish:(id)webView state:(MOSAICHostedWebViewState*)state {
    [self mosaic_navigationDidFinish:webView state:state];
    MosaicHostedSendStateSnapshot(state);
}

- (void)mosaic_navigationDidFail:(id)webView
                           error:(NSError*)error
                           state:(MOSAICHostedWebViewState*)state {
    [self mosaic_navigationDidFail:webView error:error state:state];
    MosaicHostedSendStateSnapshot(state);
}

- (void)mosaic_webContentProcessDidTerminateForState:(MOSAICHostedWebViewState*)state {
    if (state == nil) return;
    MosaicHostedSendGuestEvent(state,
        [@{ @"kind": @"webViewContentProcessTerminated" } mutableCopy]);
}

- (void)mosaic_titleDidChangeForState:(MOSAICHostedWebViewState*)state {
    if (state == nil || state.webView == nil) return;
    NSString* title = MosaicHostedSend0(state.webView, "title");
    NSURL* url = MosaicHostedSend0(state.webView, "URL");
    MosaicHostedSendGuestEvent(state, [@{
        @"kind": @"webViewTitleChanged",
        @"title": title ?: @"",
        @"url": url.absoluteString ?: @"",
    } mutableCopy]);
}
@end

@implementation MOSAICHostedNavigationDelegate (MosaicHostedRustEdgeCases)
- (void)mosaic_webView:(id)webView
        decidePolicyForNavigationResponse:(id)response
        decisionHandler:(void (^)(NSInteger))decisionHandler {
    (void)webView;
    [self.manager mosaic_decideNavigationResponse:response
                                          handler:decisionHandler
                                            state:self.state];
}

- (void)webViewWebContentProcessDidTerminate:(id)webView {
    (void)webView;
    [self.manager mosaic_webContentProcessDidTerminateForState:self.state];
}
@end

static void MosaicHostedInstallHostExchange(Class cls, SEL original, SEL replacement) {
    Method a = class_getInstanceMethod(cls, original);
    Method b = class_getInstanceMethod(cls, replacement);
    if (a != NULL && b != NULL) method_exchangeImplementations(a, b);
}

__attribute__((constructor))
static void MosaicHostedInstallNativeRustContracts(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass != Nil) {
        MosaicHostedInstallHostExchange(managerClass,
            @selector(handleRecord:), @selector(mosaic_handleRecord:));
        MosaicHostedInstallHostExchange(managerClass,
            @selector(decideNavigationAction:handler:state:),
            @selector(mosaic_decideNavigationAction:handler:state:));
        MosaicHostedInstallHostExchange(managerClass,
            @selector(navigationDidCommit:state:),
            @selector(mosaic_navigationDidCommit:state:));
        MosaicHostedInstallHostExchange(managerClass,
            @selector(navigationDidFinish:state:),
            @selector(mosaic_navigationDidFinish:state:));
        MosaicHostedInstallHostExchange(managerClass,
            @selector(navigationDidFail:error:state:),
            @selector(mosaic_navigationDidFail:error:state:));
    }

    Class delegateClass = NSClassFromString(@"MOSAICHostedNavigationDelegate");
    if (delegateClass != Nil) {
        MosaicHostedInstallHostExchange(delegateClass,
            sel_registerName("webView:decidePolicyForNavigationResponse:decisionHandler:"),
            @selector(mosaic_webView:decidePolicyForNavigationResponse:decisionHandler:));
    }
}
