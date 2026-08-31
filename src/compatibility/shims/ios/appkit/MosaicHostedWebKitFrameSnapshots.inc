/*
 * Mosaic — hosted WebKit frame snapshot bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: preserves the exact transient WKFrameInfo snapshot exposed by native
 *         WebKit behind an opaque token. Tokens are not logical frame IDs and
 *         are valid only for the current runner generation and hosted WebView.
 *
 * Changelog:
 * - 2026-08-31: add frame-snapshot proxies and frame-targeted JavaScript calls.
 * - 2026-08-31: preserve source/target snapshots on navigation actions.
 * - 2026-08-31: resolve WKFrameInfo.webView through the weak registry instead
 *               of retaining a non-zeroing associated object pointer.
 * - 2026-08-31: wrap the complete guest control chain, including new windows.
 */

static char MosaicHostedFrameTokenKey;
static char MosaicHostedFrameMainKey;
static char MosaicHostedFrameOriginKey;
static char MosaicHostedFrameWebViewKey;
static char MosaicHostedNavigationSourceFrameKey;
static char MosaicHostedNavigationTargetFrameKey;
static NSString* const MosaicHostedCurrentFramePayloadThreadKey =
    @"dev.mosaic.hosted-webkit.current-frame-payload";

@interface WKFrameInfo (MosaicHostedFrameSnapshot)
@property(nonatomic, copy) NSString* mosaicFrameToken;
@property(nonatomic, assign, getter=isMainFrame) BOOL mainFrame;
@property(nonatomic, strong) WKSecurityOrigin* securityOrigin;
@property(nonatomic, weak) WKWebView* webView;
- (instancetype)mosaic_frameSnapshotInit;
@end

@implementation WKFrameInfo (MosaicHostedFrameSnapshot)
- (NSString*)mosaicFrameToken {
    return objc_getAssociatedObject(self, &MosaicHostedFrameTokenKey);
}
- (void)setMosaicFrameToken:(NSString*)value {
    objc_setAssociatedObject(self, &MosaicHostedFrameTokenKey, [value copy],
                             OBJC_ASSOCIATION_COPY_NONATOMIC);
}
- (BOOL)isMainFrame {
    return [objc_getAssociatedObject(self, &MosaicHostedFrameMainKey) boolValue];
}
- (void)setMainFrame:(BOOL)value {
    objc_setAssociatedObject(self, &MosaicHostedFrameMainKey, @(value),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
- (WKSecurityOrigin*)securityOrigin {
    return objc_getAssociatedObject(self, &MosaicHostedFrameOriginKey);
}
- (void)setSecurityOrigin:(WKSecurityOrigin*)value {
    objc_setAssociatedObject(self, &MosaicHostedFrameOriginKey, value,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
- (WKWebView*)webView {
    NSString* webViewID = objc_getAssociatedObject(self, &MosaicHostedFrameWebViewKey);
    if (webViewID.length == 0) return nil;
    return MosaicHostedWeakWebViewLookup(@{ @"id": webViewID });
}
- (void)setWebView:(WKWebView*)value {
    NSString* webViewID = value.mosaicWebViewID;
    objc_setAssociatedObject(self, &MosaicHostedFrameWebViewKey,
                             webViewID.length > 0 ? [webViewID copy] : nil,
                             OBJC_ASSOCIATION_COPY_NONATOMIC);
}
- (instancetype)mosaic_frameSnapshotInit {
    WKFrameInfo* frame = [self mosaic_frameSnapshotInit];
    NSDictionary* payload = NSThread.currentThread.threadDictionary[
        MosaicHostedCurrentFramePayloadThreadKey];
    if (![payload isKindOfClass:NSDictionary.class]) return frame;

    NSString* token = [payload[@"frameToken"] isKindOfClass:NSString.class]
        ? payload[@"frameToken"] : nil;
    if (token.length == 0) return frame;
    frame.mosaicFrameToken = token;
    frame.mainFrame = [payload[@"frameIsMain"] boolValue];
    frame.webView = MosaicHostedWeakWebViewLookup(payload);

    NSDictionary* originRecord = [payload[@"frameSecurityOrigin"]
        isKindOfClass:NSDictionary.class] ? payload[@"frameSecurityOrigin"] : nil;
    if (originRecord != nil) {
        WKSecurityOrigin* origin = [WKSecurityOrigin new];
        origin.protocol = [originRecord[@"protocol"] isKindOfClass:NSString.class]
            ? originRecord[@"protocol"] : @"";
        origin.host = [originRecord[@"host"] isKindOfClass:NSString.class]
            ? originRecord[@"host"] : @"";
        origin.port = [originRecord[@"port"] integerValue];
        frame.securityOrigin = origin;
    }
    return frame;
}
@end

static WKFrameInfo* MosaicHostedGuestFrameSnapshotFromRecord(NSDictionary* record,
                                                             WKWebView* webView) {
    if (![record isKindOfClass:NSDictionary.class] ||
        ![record[@"frameToken"] isKindOfClass:NSString.class] ||
        [record[@"frameToken"] length] == 0) return nil;
    NSMutableDictionary* threadState = NSThread.currentThread.threadDictionary;
    id previous = threadState[MosaicHostedCurrentFramePayloadThreadKey];
    NSMutableDictionary* scoped = [record mutableCopy];
    if (webView.mosaicWebViewID.length > 0) scoped[@"id"] = webView.mosaicWebViewID;
    threadState[MosaicHostedCurrentFramePayloadThreadKey] = scoped;
    WKFrameInfo* frame = [WKFrameInfo new];
    frame.request = MosaicHostedRequestFromPayload(record) ?:
        [NSURLRequest requestWithURL:webView.URL ?: [NSURL URLWithString:@"about:blank"]];
    if (previous != nil) threadState[MosaicHostedCurrentFramePayloadThreadKey] = previous;
    else [threadState removeObjectForKey:MosaicHostedCurrentFramePayloadThreadKey];
    return frame;
}

@interface WKNavigationAction (MosaicHostedFrameSnapshot)
@property(nonatomic, strong) WKFrameInfo* sourceFrame;
@property(nonatomic, strong) WKFrameInfo* targetFrame;
- (instancetype)mosaic_frameSnapshotActionInit;
@end

@implementation WKNavigationAction (MosaicHostedFrameSnapshot)
- (WKFrameInfo*)sourceFrame {
    return objc_getAssociatedObject(self, &MosaicHostedNavigationSourceFrameKey);
}
- (void)setSourceFrame:(WKFrameInfo*)frame {
    objc_setAssociatedObject(self, &MosaicHostedNavigationSourceFrameKey, frame,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
- (WKFrameInfo*)targetFrame {
    return objc_getAssociatedObject(self, &MosaicHostedNavigationTargetFrameKey);
}
- (void)setTargetFrame:(WKFrameInfo*)frame {
    objc_setAssociatedObject(self, &MosaicHostedNavigationTargetFrameKey, frame,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
- (instancetype)mosaic_frameSnapshotActionInit {
    WKNavigationAction* action = [self mosaic_frameSnapshotActionInit];
    NSDictionary* payload = NSThread.currentThread.threadDictionary[
        MosaicHostedCurrentFramePayloadThreadKey];
    if (![payload isKindOfClass:NSDictionary.class]) return action;
    WKWebView* webView = MosaicHostedWeakWebViewLookup(payload);
    action.sourceFrame = MosaicHostedGuestFrameSnapshotFromRecord(payload[@"sourceFrame"], webView);
    action.targetFrame = MosaicHostedGuestFrameSnapshotFromRecord(payload[@"targetFrame"], webView);
    return action;
}
@end

static NSError* MosaicHostedInvalidFrameSnapshotError(void) {
    return [NSError errorWithDomain:@"MosaicHostedWebKit" code:17
        userInfo:@{NSLocalizedDescriptionKey:
            @"WKFrameInfo is not a live Mosaic-hosted frame snapshot"}];
}

@interface WKWebView (MosaicHostedFrameTargeting)
- (void)mosaic_frameEvaluateJavaScript:(NSString*)javaScriptString
                               inFrame:(WKFrameInfo*)frame
                        inContentWorld:(WKContentWorld*)contentWorld
                     completionHandler:(void (^)(id, NSError*))completionHandler;
- (void)mosaic_frameCallAsyncJavaScript:(NSString*)functionBody
                              arguments:(NSDictionary<NSString*, id>*)arguments
                                inFrame:(WKFrameInfo*)frame
                         inContentWorld:(WKContentWorld*)contentWorld
                      completionHandler:(void (^)(id, NSError*))completionHandler;
@end

@implementation WKWebView (MosaicHostedFrameTargeting)
- (void)mosaic_frameEvaluateJavaScript:(NSString*)javaScriptString
                               inFrame:(WKFrameInfo*)frame
                        inContentWorld:(WKContentWorld*)contentWorld
                     completionHandler:(void (^)(id, NSError*))completionHandler {
    if (frame == nil) {
        [self mosaic_frameEvaluateJavaScript:javaScriptString
                                     inFrame:nil
                              inContentWorld:contentWorld
                           completionHandler:completionHandler];
        return;
    }
    NSString* token = frame.mosaicFrameToken;
    if (token.length == 0 || (frame.webView != nil && frame.webView != self)) {
        if (completionHandler) completionHandler(nil, MosaicHostedInvalidFrameSnapshotError());
        return;
    }
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil)
        self.mosaicEvaluationCallbacks[requestID] = [completionHandler copy];
    MosaicHostedWebViewPublish(@{
        @"op": @"evaluateJavaScriptInWorld", @"id": self.mosaicWebViewID ?: @"",
        @"request": requestID, @"script": javaScriptString ?: @"",
        @"world": MosaicHostedContentWorldDescriptor(contentWorld ?: WKContentWorld.pageWorld),
        @"frameToken": token,
    });
}

- (void)mosaic_frameCallAsyncJavaScript:(NSString*)functionBody
                              arguments:(NSDictionary<NSString*, id>*)arguments
                                inFrame:(WKFrameInfo*)frame
                         inContentWorld:(WKContentWorld*)contentWorld
                      completionHandler:(void (^)(id, NSError*))completionHandler {
    if (frame == nil) {
        [self mosaic_frameCallAsyncJavaScript:functionBody
                                    arguments:arguments
                                      inFrame:nil
                               inContentWorld:contentWorld
                            completionHandler:completionHandler];
        return;
    }
    NSString* token = frame.mosaicFrameToken;
    if (token.length == 0 || (frame.webView != nil && frame.webView != self)) {
        if (completionHandler) completionHandler(nil, MosaicHostedInvalidFrameSnapshotError());
        return;
    }
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil)
        self.mosaicEvaluationCallbacks[requestID] = [completionHandler copy];
    MosaicHostedWebViewPublish(@{
        @"op": @"callAsyncJavaScript", @"id": self.mosaicWebViewID ?: @"",
        @"request": requestID, @"script": functionBody ?: @"",
        @"arguments": MosaicHostedEncodeModernJavaScriptValue(arguments ?: @{}),
        @"world": MosaicHostedContentWorldDescriptor(contentWorld ?: WKContentWorld.pageWorld),
        @"frameToken": token,
    });
}
@end

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    NSMutableDictionary* threadState = NSThread.currentThread.threadDictionary;
    id previous = threadState[MosaicHostedCurrentFramePayloadThreadKey];
    threadState[MosaicHostedCurrentFramePayloadThreadKey] = payload ?: @{};
    BOOL handled = MosaicHostedWebViewHandleControlPayloadNewWindows(payload);
    if (previous != nil) threadState[MosaicHostedCurrentFramePayloadThreadKey] = previous;
    else [threadState removeObjectForKey:MosaicHostedCurrentFramePayloadThreadKey];
    return handled;
}

__attribute__((constructor))
static void MosaicHostedInstallFrameSnapshotContracts(void) {
    Class frameClass = NSClassFromString(@"WKFrameInfo");
    if (frameClass != Nil) {
        MosaicHostedInstallExchange(frameClass, @selector(init),
                                    @selector(mosaic_frameSnapshotInit));
    }
    Class actionClass = NSClassFromString(@"WKNavigationAction");
    if (actionClass != Nil) {
        MosaicHostedInstallExchange(actionClass, @selector(init),
                                    @selector(mosaic_frameSnapshotActionInit));
    }
    Class webViewClass = NSClassFromString(@"WKWebView");
    if (webViewClass != Nil) {
        MosaicHostedInstallExchange(
            webViewClass,
            sel_registerName("evaluateJavaScript:inFrame:inContentWorld:completionHandler:"),
            @selector(mosaic_frameEvaluateJavaScript:inFrame:inContentWorld:completionHandler:));
        MosaicHostedInstallExchange(
            webViewClass,
            sel_registerName("callAsyncJavaScript:arguments:inFrame:inContentWorld:completionHandler:"),
            @selector(mosaic_frameCallAsyncJavaScript:arguments:inFrame:inContentWorld:completionHandler:));
    }
}
