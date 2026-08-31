/*
 * Mosaic — hosted native WebKit UI-delegate provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: owns the real WKUIDelegate surface for the iPadOS WKWebView and
 *         forwards guest-observable asynchronous UI decisions over the
 *         generation-bound control lane.
 * Changelog:
 * - 2026-08-31: add JavaScript dialog and media-permission forwarding.
 */

static char MosaicHostedUIDelegateKey;
static char MosaicHostedUIPendingDecisionsKey;
static const NSTimeInterval MosaicHostedUIDecisionTimeout = 10.0;

static NSMutableDictionary<NSString*, id>* MosaicHostedUIPendingDecisions(
    MOSAICHostedWebViewState* state) {
    NSMutableDictionary* pending = objc_getAssociatedObject(state, &MosaicHostedUIPendingDecisionsKey);
    if (pending == nil) {
        pending = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(state, &MosaicHostedUIPendingDecisionsKey, pending,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return pending;
}

static NSDictionary* MosaicHostedFramePayload(id frameInfo) {
    NSURLRequest* request = MosaicHostedSend0(frameInfo, "request");
    return MosaicHostedRequestPayload(request);
}

static NSDictionary* MosaicHostedSecurityOriginPayload(id origin) {
    if (origin == nil) return @{};
    id scheme = MosaicHostedSend0(origin, "protocol");
    id host = MosaicHostedSend0(origin, "host");
    SEL portSelector = sel_registerName("port");
    NSInteger port = [origin respondsToSelector:portSelector]
        ? ((NSInteger (*)(id, SEL))objc_msgSend)(origin, portSelector) : 0;
    return @{
        @"protocol": [scheme isKindOfClass:NSString.class] ? scheme : @"",
        @"host": [host isKindOfClass:NSString.class] ? host : @"",
        @"port": @(port),
    };
}

static BOOL MosaicHostedQueueUIDecision(MOSAICHostedWebViewState* state,
                                        NSMutableDictionary* event,
                                        void (^resolver)(id value),
                                        id fallbackValue) {
    if (state == nil || event == nil || resolver == nil) return NO;
    NSString* requestID = NSUUID.UUID.UUIDString;
    event[@"request"] = requestID;
    MosaicHostedUIPendingDecisions(state)[requestID] = [resolver copy];
    if (!MosaicHostedSendGuestEvent(state, event)) {
        [MosaicHostedUIPendingDecisions(state) removeObjectForKey:requestID];
        resolver(fallbackValue);
        return NO;
    }

    __weak MOSAICHostedWebViewState* weakState = state;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                 (int64_t)(MosaicHostedUIDecisionTimeout * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        MOSAICHostedWebViewState* strongState = weakState;
        void (^pending)(id) = requestID.length > 0
            ? MosaicHostedUIPendingDecisions(strongState)[requestID] : nil;
        if (pending == nil) return;
        [MosaicHostedUIPendingDecisions(strongState) removeObjectForKey:requestID];
        pending(fallbackValue);
    });
    return YES;
}

@interface MOSAICHostedUIDelegate : NSObject
@property(nonatomic, weak) MOSAICHostedWebViewState* state;
@end

@implementation MOSAICHostedUIDelegate

- (void)webView:(id)webView
        runJavaScriptAlertPanelWithMessage:(NSString*)message
        initiatedByFrame:(id)frame
        completionHandler:(void (^)(void))completionHandler {
    (void)webView;
    NSMutableDictionary* event = [@{
        @"kind": @"webViewUIJavaScriptAlert",
        @"message": message ?: @"",
    } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedFramePayload(frame)];
    void (^resolver)(id) = ^(id value) {
        (void)value;
        if (completionHandler) completionHandler();
    };
    MosaicHostedQueueUIDecision(self.state, event, resolver, NSNull.null);
}

- (void)webView:(id)webView
        runJavaScriptConfirmPanelWithMessage:(NSString*)message
        initiatedByFrame:(id)frame
        completionHandler:(void (^)(BOOL))completionHandler {
    (void)webView;
    NSMutableDictionary* event = [@{
        @"kind": @"webViewUIJavaScriptConfirm",
        @"message": message ?: @"",
    } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedFramePayload(frame)];
    void (^resolver)(id) = ^(id value) {
        if (completionHandler) completionHandler([value boolValue]);
    };
    MosaicHostedQueueUIDecision(self.state, event, resolver, @NO);
}

- (void)webView:(id)webView
        runJavaScriptTextInputPanelWithPrompt:(NSString*)prompt
        defaultText:(NSString*)defaultText
        initiatedByFrame:(id)frame
        completionHandler:(void (^)(NSString*))completionHandler {
    (void)webView;
    NSMutableDictionary* event = [@{
        @"kind": @"webViewUIJavaScriptPrompt",
        @"prompt": prompt ?: @"",
        @"defaultText": defaultText ?: @"",
    } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedFramePayload(frame)];
    void (^resolver)(id) = ^(id value) {
        NSString* text = [value isKindOfClass:NSString.class] ? value : nil;
        if (completionHandler) completionHandler(text);
    };
    MosaicHostedQueueUIDecision(self.state, event, resolver, NSNull.null);
}

- (void)webView:(id)webView
        requestMediaCapturePermissionForOrigin:(id)origin
        initiatedByFrame:(id)frame
        type:(NSInteger)captureType
        decisionHandler:(void (^)(NSInteger))decisionHandler {
    (void)webView;
    NSMutableDictionary* event = [@{
        @"kind": @"webViewUIMediaPermission",
        @"origin": MosaicHostedSecurityOriginPayload(origin),
        @"captureType": @(captureType),
    } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedFramePayload(frame)];
    void (^resolver)(id) = ^(id value) {
        if (decisionHandler) decisionHandler([value integerValue]);
    };
    // WKPermissionDecisionPrompt is the safest fallback: native WebKit remains
    // responsible for the final platform permission instead of auto-granting.
    MosaicHostedQueueUIDecision(self.state, event, resolver, @2);
}

@end

static void MosaicHostedInstallNativeUIDelegate(MOSAICHostedWebViewState* state) {
    if (state == nil || state.webView == nil ||
        objc_getAssociatedObject(state, &MosaicHostedUIDelegateKey) != nil) return;
    MOSAICHostedUIDelegate* delegate = [MOSAICHostedUIDelegate new];
    delegate.state = state;
    SEL selector = sel_registerName("setUIDelegate:");
    if (![state.webView respondsToSelector:selector]) return;
    ((void (*)(id, SEL, id))objc_msgSend)(state.webView, selector, delegate);
    objc_setAssociatedObject(state, &MosaicHostedUIDelegateKey, delegate,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

static void MosaicHostedCancelPendingUIDecisions(MOSAICHostedWebViewState* state) {
    if (state == nil) return;
    NSDictionary* pending = [MosaicHostedUIPendingDecisions(state) copy];
    [MosaicHostedUIPendingDecisions(state) removeAllObjects];
    [pending enumerateKeysAndObjectsUsingBlock:^(NSString* key, id block, BOOL* stop) {
        (void)key; (void)stop;
        void (^resolver)(id) = block;
        if (resolver) resolver(NSNull.null);
    }];
}

@interface MOSAICHostedWebViewManager (MosaicHostedUIDelegateProvider)
- (void)mosaic_uiHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedUIDelegateProvider)
- (void)mosaic_uiHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    if ([op isEqualToString:@"uiDecision"]) {
        MOSAICHostedWebViewState* state = [self stateForRecord:record];
        NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class]
            ? record[@"inputKey"] : nil;
        NSString* requestID = [record[@"request"] isKindOfClass:NSString.class]
            ? record[@"request"] : nil;
        if (state == nil || inputKey.length == 0 ||
            ![inputKey isEqualToString:state.inputKey] || requestID.length == 0) return;
        void (^resolver)(id) = MosaicHostedUIPendingDecisions(state)[requestID];
        if (resolver == nil) return;
        [MosaicHostedUIPendingDecisions(state) removeObjectForKey:requestID];
        id value = record[@"value"];
        resolver(value == NSNull.null ? nil : value);
        return;
    }

    if ([op isEqualToString:@"destroy"]) {
        MOSAICHostedWebViewState* state = [self stateForRecord:record];
        if (state != nil) MosaicHostedCancelPendingUIDecisions(state);
    }
    [self mosaic_uiHandleRecord:record];
}
@end

__attribute__((constructor))
static void MosaicHostedInstallUIDelegateProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass, @selector(mosaic_uiHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
