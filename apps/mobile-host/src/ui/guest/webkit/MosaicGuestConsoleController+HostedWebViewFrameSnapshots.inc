/*
 * Mosaic — hosted native WebKit frame snapshots
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: preserves the exact transient WKFrameInfo objects supplied by native
 *         WebKit behind generation-bound opaque tokens. A token identifies one
 *         observed WKFrameInfo snapshot, not a logical frame across callbacks.
 *
 * Changelog:
 * - 2026-08-31: add bounded native WKFrameInfo snapshot retention and lookup.
 * - 2026-08-31: route classic/modern IPC, UI callbacks, navigation policy and
 *               frame-targeted JavaScript through the snapshot registry.
 * - 2026-08-31: move frame-aware navigation policy to the native delegate so
 *               the manager has one authoritative EdgeCases implementation.
 */

static char MosaicHostedFrameSnapshotTokenKey;
static char MosaicHostedFrameSnapshotsKey;
static char MosaicHostedFrameSnapshotOrderKey;
static const NSUInteger MosaicHostedFrameSnapshotLimit = 256;

static NSMutableDictionary<NSString*, id>* MosaicHostedFrameSnapshots(
    MOSAICHostedWebViewState* state) {
    NSMutableDictionary* snapshots = objc_getAssociatedObject(
        state, &MosaicHostedFrameSnapshotsKey);
    if (snapshots == nil) {
        snapshots = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(state, &MosaicHostedFrameSnapshotsKey, snapshots,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return snapshots;
}

static NSMutableArray<NSString*>* MosaicHostedFrameSnapshotOrder(
    MOSAICHostedWebViewState* state) {
    NSMutableArray* order = objc_getAssociatedObject(state, &MosaicHostedFrameSnapshotOrderKey);
    if (order == nil) {
        order = [NSMutableArray array];
        objc_setAssociatedObject(state, &MosaicHostedFrameSnapshotOrderKey, order,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return order;
}

static NSString* MosaicHostedRetainFrameSnapshot(MOSAICHostedWebViewState* state,
                                                  id frameInfo) {
    if (state == nil || frameInfo == nil) return nil;
    NSString* token = objc_getAssociatedObject(frameInfo, &MosaicHostedFrameSnapshotTokenKey);
    if (token.length == 0) {
        token = NSUUID.UUID.UUIDString;
        objc_setAssociatedObject(frameInfo, &MosaicHostedFrameSnapshotTokenKey, token,
                                 OBJC_ASSOCIATION_COPY_NONATOMIC);
    }

    NSMutableDictionary* snapshots = MosaicHostedFrameSnapshots(state);
    NSMutableArray* order = MosaicHostedFrameSnapshotOrder(state);
    if (snapshots[token] == nil) {
        snapshots[token] = frameInfo;
        [order addObject:token];
    }
    while (order.count > MosaicHostedFrameSnapshotLimit) {
        NSString* oldest = order.firstObject;
        [order removeObjectAtIndex:0];
        if (oldest.length > 0) [snapshots removeObjectForKey:oldest];
    }
    return token;
}

static id MosaicHostedNativeFrameSnapshot(MOSAICHostedWebViewState* state,
                                           NSString* token) {
    if (state == nil || token.length == 0) return nil;
    return MosaicHostedFrameSnapshots(state)[token];
}

static NSDictionary* MosaicHostedNativeSecurityOriginSnapshotPayload(id origin) {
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

static NSDictionary* MosaicHostedFrameSnapshotPayload(MOSAICHostedWebViewState* state,
                                                       id frameInfo) {
    if (state == nil || frameInfo == nil) return @{};
    NSString* token = MosaicHostedRetainFrameSnapshot(state, frameInfo);
    if (token.length == 0) return @{};

    NSURLRequest* request = MosaicHostedSend0(frameInfo, "request");
    NSMutableDictionary* payload = [MosaicHostedRequestPayload(request) mutableCopy];
    payload[@"frameToken"] = token;

    SEL mainSelector = sel_registerName("isMainFrame");
    if ([frameInfo respondsToSelector:mainSelector]) {
        payload[@"frameIsMain"] = @(((BOOL (*)(id, SEL))objc_msgSend)(
            frameInfo, mainSelector));
    } else {
        SEL fallback = sel_registerName("mainFrame");
        if ([frameInfo respondsToSelector:fallback]) {
            payload[@"frameIsMain"] = @(((BOOL (*)(id, SEL))objc_msgSend)(
                frameInfo, fallback));
        }
    }
    id origin = MosaicHostedSend0(frameInfo, "securityOrigin");
    NSDictionary* originPayload = MosaicHostedNativeSecurityOriginSnapshotPayload(origin);
    if (originPayload.count > 0) payload[@"frameSecurityOrigin"] = originPayload;
    return payload;
}

static void MosaicHostedReleaseFrameSnapshots(MOSAICHostedWebViewState* state) {
    if (state == nil) return;
    [MosaicHostedFrameSnapshots(state) removeAllObjects];
    [MosaicHostedFrameSnapshotOrder(state) removeAllObjects];
}

static void MosaicHostedSendInvalidFrameResult(MOSAICHostedWebViewState* state,
                                               NSString* requestID) {
    NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:17
        userInfo:@{NSLocalizedDescriptionKey:
            @"WKFrameInfo snapshot is no longer retained by this hosted WebView"}];
    MosaicHostedSendModernJavaScriptResult(state, requestID, nil, error);
}

@interface MOSAICHostedWebViewManager (MosaicHostedFrameSnapshotProvider)
- (void)mosaic_frameSnapshotSendScriptMessage:(id)message
                                         state:(MOSAICHostedWebViewState*)state
                                          name:(NSString*)name;
- (void)mosaic_frameSnapshotHandleRecord:(NSDictionary*)record;
- (void)mosaic_frameSnapshotContentProcessDidTerminateForState:
    (MOSAICHostedWebViewState*)state;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedFrameSnapshotProvider)
- (void)mosaic_frameSnapshotSendScriptMessage:(id)message
                                         state:(MOSAICHostedWebViewState*)state
                                          name:(NSString*)name {
    id body = MosaicHostedSend0(message, "body") ?: @"";
    id frameInfo = MosaicHostedSend0(message, "frameInfo");
    NSMutableDictionary* event = [@{
        @"kind": @"webViewScriptMessage",
        @"name": name ?: @"",
        @"body": body,
    } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedFrameSnapshotPayload(state, frameInfo)];
    MosaicHostedSendGuestEvent(state, event);
}

- (void)mosaic_frameSnapshotHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    NSString* frameToken = [record[@"frameToken"] isKindOfClass:NSString.class]
        ? record[@"frameToken"] : nil;

    if (([op isEqualToString:@"evaluateJavaScriptInWorld"] ||
         [op isEqualToString:@"callAsyncJavaScript"]) && frameToken.length > 0) {
        MOSAICHostedWebViewState* state = [self stateForRecord:record];
        NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class]
            ? record[@"inputKey"] : nil;
        NSString* requestID = [record[@"request"] isKindOfClass:NSString.class]
            ? record[@"request"] : nil;
        NSString* script = [record[@"script"] isKindOfClass:NSString.class]
            ? record[@"script"] : nil;
        if (state == nil || inputKey.length == 0 ||
            ![inputKey isEqualToString:state.inputKey] || requestID.length == 0 ||
            script == nil) return;

        id frame = MosaicHostedNativeFrameSnapshot(state, frameToken);
        if (frame == nil) {
            MosaicHostedSendInvalidFrameResult(state, requestID);
            return;
        }
        NSDictionary* worldDescriptor = [record[@"world"] isKindOfClass:NSDictionary.class]
            ? record[@"world"] : @{ @"kind": @"page" };
        id world = MosaicHostedNativeContentWorld(worldDescriptor);
        if (world == nil) {
            NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:14
                userInfo:@{NSLocalizedDescriptionKey: @"native WKContentWorld unavailable"}];
            MosaicHostedSendModernJavaScriptResult(state, requestID, nil, error);
            return;
        }

        __weak MOSAICHostedWebViewState* weakState = state;
        void (^completion)(id, NSError*) = ^(id value, NSError* error) {
            MOSAICHostedWebViewState* strongState = weakState;
            if (strongState != nil)
                MosaicHostedSendModernJavaScriptResult(strongState, requestID, value, error);
        };
        if ([op isEqualToString:@"evaluateJavaScriptInWorld"]) {
            SEL selector = sel_registerName(
                "evaluateJavaScript:inFrame:inContentWorld:completionHandler:");
            if (![state.webView respondsToSelector:selector]) {
                NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:15
                    userInfo:@{NSLocalizedDescriptionKey:
                        @"native content-world evaluation unavailable"}];
                MosaicHostedSendModernJavaScriptResult(state, requestID, nil, error);
                return;
            }
            ((void (*)(id, SEL, id, id, id, id))objc_msgSend)(
                state.webView, selector, script, frame, world, [completion copy]);
        } else {
            SEL selector = sel_registerName(
                "callAsyncJavaScript:arguments:inFrame:inContentWorld:completionHandler:");
            if (![state.webView respondsToSelector:selector]) {
                NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:16
                    userInfo:@{NSLocalizedDescriptionKey:
                        @"native async JavaScript evaluation unavailable"}];
                MosaicHostedSendModernJavaScriptResult(state, requestID, nil, error);
                return;
            }
            NSDictionary* arguments = MosaicHostedNativeDecodeJavaScriptValue(record[@"arguments"]);
            if (![arguments isKindOfClass:NSDictionary.class]) arguments = @{};
            ((void (*)(id, SEL, id, id, id, id, id))objc_msgSend)(
                state.webView, selector, script, arguments, frame, world, [completion copy]);
        }
        return;
    }

    if ([op isEqualToString:@"destroy"]) {
        MOSAICHostedWebViewState* state = [self stateForRecord:record];
        if (state != nil) MosaicHostedReleaseFrameSnapshots(state);
    }
    [self mosaic_frameSnapshotHandleRecord:record];
}

- (void)mosaic_frameSnapshotContentProcessDidTerminateForState:
    (MOSAICHostedWebViewState*)state {
    MosaicHostedReleaseFrameSnapshots(state);
    [self mosaic_frameSnapshotContentProcessDidTerminateForState:state];
}
@end

@implementation MOSAICHostedNavigationDelegate (MosaicHostedFrameSnapshots)
- (void)mosaic_frame_webView:(id)webView
        decidePolicyForNavigationAction:(id)action
        decisionHandler:(void (^)(NSInteger))decisionHandler {
    (void)webView;
    MOSAICHostedWebViewState* state = self.state;
    if (state == nil || decisionHandler == nil) {
        if (decisionHandler) decisionHandler(1);
        return;
    }

    NSURLRequest* request = MosaicHostedSend0(action, "request");
    NSString* decisionID = NSUUID.UUID.UUIDString;
    void (^decision)(NSInteger) = [decisionHandler copy];
    state.navigationDecisions[decisionID] = decision;
    NSMutableDictionary* event = [@{
        @"kind": @"webViewNavigationPolicy",
        @"decision": decisionID,
        @"shouldPerformDownload": @(MosaicHostedSendBool0(action, "shouldPerformDownload")),
    } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedRequestPayload(request)];

    NSDictionary* source = MosaicHostedFrameSnapshotPayload(
        state, MosaicHostedSend0(action, "sourceFrame"));
    if (source.count > 0) event[@"sourceFrame"] = source;
    NSDictionary* target = MosaicHostedFrameSnapshotPayload(
        state, MosaicHostedSend0(action, "targetFrame"));
    if (target.count > 0) event[@"targetFrame"] = target;

    if (!MosaicHostedSendGuestEvent(state, event)) {
        [state.navigationDecisions removeObjectForKey:decisionID];
        decision(1);
        return;
    }
    MosaicHostedArmDecisionFallback(state, decisionID);
}
@end

@implementation MOSAICHostedModernMessageHandler (MosaicHostedFrameSnapshots)
- (void)mosaic_frame_userContentController:(id)controller
                   didReceiveScriptMessage:(id)message {
    (void)controller;
    NSMutableDictionary* event = MosaicHostedModernMessageEvent(
        message, self.state, self.name, self.world, @"webViewScriptMessageInWorld");
    id frameInfo = MosaicHostedSend0(message, "frameInfo");
    [event addEntriesFromDictionary:MosaicHostedFrameSnapshotPayload(self.state, frameInfo)];
    MosaicHostedSendGuestEvent(self.state, event);
}
@end

@implementation MOSAICHostedModernReplyMessageHandler (MosaicHostedFrameSnapshots)
- (void)mosaic_frame_userContentController:(id)controller
                   didReceiveScriptMessage:(id)message
                              replyHandler:(void (^)(id, NSString*))replyHandler {
    (void)controller;
    MOSAICHostedWebViewState* state = self.state;
    if (state == nil || replyHandler == nil) {
        if (replyHandler) replyHandler(nil, @"Mosaic WebKit guest is unavailable");
        return;
    }
    NSString* requestID = NSUUID.UUID.UUIDString;
    MosaicHostedModernPendingReplies(state)[requestID] = [replyHandler copy];
    NSMutableDictionary* event = MosaicHostedModernMessageEvent(
        message, state, self.name, self.world, @"webViewScriptMessageWithReply");
    id frameInfo = MosaicHostedSend0(message, "frameInfo");
    [event addEntriesFromDictionary:MosaicHostedFrameSnapshotPayload(state, frameInfo)];
    event[@"request"] = requestID;
    if (!MosaicHostedSendGuestEvent(state, event)) {
        [MosaicHostedModernPendingReplies(state) removeObjectForKey:requestID];
        replyHandler(nil, @"Mosaic WebKit control lane unavailable");
        return;
    }
    __weak MOSAICHostedWebViewState* weakState = state;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                 (int64_t)(MosaicHostedModernReplyTimeout * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        MOSAICHostedWebViewState* strongState = weakState;
        void (^pending)(id, NSString*) = requestID.length > 0
            ? MosaicHostedModernPendingReplies(strongState)[requestID] : nil;
        if (pending == nil) return;
        [MosaicHostedModernPendingReplies(strongState) removeObjectForKey:requestID];
        pending(nil, @"Mosaic WebKit script reply timed out");
    });
}
@end

@implementation MOSAICHostedUIDelegate (MosaicHostedFrameSnapshots)
- (void)mosaic_frame_webView:(id)webView
        runJavaScriptAlertPanelWithMessage:(NSString*)message
        initiatedByFrame:(id)frame
        completionHandler:(void (^)(void))completionHandler {
    (void)webView;
    NSMutableDictionary* event = [@{
        @"kind": @"webViewUIJavaScriptAlert",
        @"message": message ?: @"",
    } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedFrameSnapshotPayload(self.state, frame)];
    void (^resolver)(id) = ^(id value) {
        (void)value;
        if (completionHandler) completionHandler();
    };
    MosaicHostedQueueUIDecision(self.state, event, resolver, NSNull.null);
}

- (void)mosaic_frame_webView:(id)webView
        runJavaScriptConfirmPanelWithMessage:(NSString*)message
        initiatedByFrame:(id)frame
        completionHandler:(void (^)(BOOL))completionHandler {
    (void)webView;
    NSMutableDictionary* event = [@{
        @"kind": @"webViewUIJavaScriptConfirm",
        @"message": message ?: @"",
    } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedFrameSnapshotPayload(self.state, frame)];
    void (^resolver)(id) = ^(id value) {
        if (completionHandler) completionHandler([value boolValue]);
    };
    MosaicHostedQueueUIDecision(self.state, event, resolver, @NO);
}

- (void)mosaic_frame_webView:(id)webView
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
    [event addEntriesFromDictionary:MosaicHostedFrameSnapshotPayload(self.state, frame)];
    void (^resolver)(id) = ^(id value) {
        NSString* text = [value isKindOfClass:NSString.class] ? value : nil;
        if (completionHandler) completionHandler(text);
    };
    MosaicHostedQueueUIDecision(self.state, event, resolver, NSNull.null);
}

- (void)mosaic_frame_webView:(id)webView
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
    [event addEntriesFromDictionary:MosaicHostedFrameSnapshotPayload(self.state, frame)];
    void (^resolver)(id) = ^(id value) {
        if (decisionHandler) decisionHandler([value integerValue]);
    };
    MosaicHostedQueueUIDecision(self.state, event, resolver, @2);
}
@end

__attribute__((constructor))
static void MosaicHostedInstallFrameSnapshotProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass != Nil) {
        Method sendMessage = class_getInstanceMethod(
            managerClass, @selector(sendScriptMessage:state:name:));
        Method framedSendMessage = class_getInstanceMethod(
            managerClass, @selector(mosaic_frameSnapshotSendScriptMessage:state:name:));
        if (sendMessage != NULL && framedSendMessage != NULL)
            method_exchangeImplementations(sendMessage, framedSendMessage);

        Method handle = class_getInstanceMethod(managerClass, @selector(handleRecord:));
        Method framedHandle = class_getInstanceMethod(
            managerClass, @selector(mosaic_frameSnapshotHandleRecord:));
        if (handle != NULL && framedHandle != NULL)
            method_exchangeImplementations(handle, framedHandle);

        Method terminate = class_getInstanceMethod(
            managerClass, @selector(mosaic_webContentProcessDidTerminateForState:));
        Method framedTerminate = class_getInstanceMethod(
            managerClass, @selector(mosaic_frameSnapshotContentProcessDidTerminateForState:));
        if (terminate != NULL && framedTerminate != NULL)
            method_exchangeImplementations(terminate, framedTerminate);
    }

    Class navigationDelegate = NSClassFromString(@"MOSAICHostedNavigationDelegate");
    if (navigationDelegate != Nil) {
        Method original = class_getInstanceMethod(
            navigationDelegate,
            sel_registerName("webView:decidePolicyForNavigationAction:decisionHandler:"));
        Method replacement = class_getInstanceMethod(
            navigationDelegate,
            @selector(mosaic_frame_webView:decidePolicyForNavigationAction:decisionHandler:));
        if (original != NULL && replacement != NULL)
            method_exchangeImplementations(original, replacement);
    }

    Class modernHandler = NSClassFromString(@"MOSAICHostedModernMessageHandler");
    if (modernHandler != Nil) {
        Method original = class_getInstanceMethod(
            modernHandler, @selector(userContentController:didReceiveScriptMessage:));
        Method replacement = class_getInstanceMethod(
            modernHandler, @selector(mosaic_frame_userContentController:didReceiveScriptMessage:));
        if (original != NULL && replacement != NULL)
            method_exchangeImplementations(original, replacement);
    }

    Class replyHandler = NSClassFromString(@"MOSAICHostedModernReplyMessageHandler");
    if (replyHandler != Nil) {
        Method original = class_getInstanceMethod(
            replyHandler,
            @selector(userContentController:didReceiveScriptMessage:replyHandler:));
        Method replacement = class_getInstanceMethod(
            replyHandler,
            @selector(mosaic_frame_userContentController:didReceiveScriptMessage:replyHandler:));
        if (original != NULL && replacement != NULL)
            method_exchangeImplementations(original, replacement);
    }

    Class uiDelegate = NSClassFromString(@"MOSAICHostedUIDelegate");
    if (uiDelegate != Nil) {
        struct {
            SEL original;
            SEL replacement;
        } exchanges[] = {
            {
                sel_registerName("webView:runJavaScriptAlertPanelWithMessage:initiatedByFrame:completionHandler:"),
                @selector(mosaic_frame_webView:runJavaScriptAlertPanelWithMessage:initiatedByFrame:completionHandler:),
            },
            {
                sel_registerName("webView:runJavaScriptConfirmPanelWithMessage:initiatedByFrame:completionHandler:"),
                @selector(mosaic_frame_webView:runJavaScriptConfirmPanelWithMessage:initiatedByFrame:completionHandler:),
            },
            {
                sel_registerName("webView:runJavaScriptTextInputPanelWithPrompt:defaultText:initiatedByFrame:completionHandler:"),
                @selector(mosaic_frame_webView:runJavaScriptTextInputPanelWithPrompt:defaultText:initiatedByFrame:completionHandler:),
            },
            {
                sel_registerName("webView:requestMediaCapturePermissionForOrigin:initiatedByFrame:type:decisionHandler:"),
                @selector(mosaic_frame_webView:requestMediaCapturePermissionForOrigin:initiatedByFrame:type:decisionHandler:),
            },
        };
        for (NSUInteger index = 0; index < sizeof(exchanges) / sizeof(exchanges[0]); ++index) {
            Method original = class_getInstanceMethod(uiDelegate, exchanges[index].original);
            Method replacement = class_getInstanceMethod(uiDelegate, exchanges[index].replacement);
            if (original != NULL && replacement != NULL)
                method_exchangeImplementations(original, replacement);
        }
    }
}
