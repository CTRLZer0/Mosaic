/*
 * Mosaic — hosted WebKit creation ordering repair
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: replays pre-construction WebKit controller state after the complete
 *         WKWebView init chain and emits an explicit construction barrier. The
 *         host keeps native materialization transactional until every adapter
 *         has published its configuration records.
 * Changelog:
 * - 2026-08-31: replay pre-init content-rule lists before construction completes.
 * - 2026-08-31: add explicit construction-complete barrier.
 * - 2026-08-31: make pre-init modern message-handler registration deterministic.
 */

#import <objc/runtime.h>

static IMP MosaicHostedPreviousOrderedWebViewInitIMP;
static char MosaicHostedDidReplayModernHandlersKey;

static void MosaicHostedReplayModernHandlersForWebView(WKWebView* webView) {
    if (webView == nil || webView.mosaicWebViewID.length == 0 ||
        objc_getAssociatedObject(webView, &MosaicHostedDidReplayModernHandlersKey) != nil) return;
    objc_setAssociatedObject(webView, &MosaicHostedDidReplayModernHandlersKey, @YES,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);

    WKUserContentController* controller = webView.configuration.userContentController;
    NSString* webViewID = webView.mosaicWebViewID;
    [[controller mosaic_worldHandlers] enumerateKeysAndObjectsUsingBlock:^(NSString* key, id handler, BOOL* stop) {
        (void)handler; (void)stop;
        NSArray<NSString*>* fields = [key componentsSeparatedByString:@":"];
        if (fields.count < 3) return;
        NSString* kind = fields[0];
        NSString* worldName = fields[1];
        NSString* name = [[fields subarrayWithRange:NSMakeRange(2, fields.count - 2)]
            componentsJoinedByString:@":"];
        if (name.length == 0) return;
        NSMutableDictionary* world = [@{ @"kind": kind.length > 0 ? kind : @"page" } mutableCopy];
        if ([kind isEqualToString:@"named"] && worldName.length > 0) world[@"name"] = worldName;
        MosaicHostedWebViewPublish(@{
            @"op": @"addWorldScriptMessageHandler",
            @"id": webViewID,
            @"name": name,
            @"world": world,
        });
    }];
    [[controller mosaic_replyHandlers] enumerateKeysAndObjectsUsingBlock:^(NSString* key, id handler, BOOL* stop) {
        (void)handler; (void)stop;
        NSArray<NSString*>* fields = [key componentsSeparatedByString:@":"];
        if (fields.count < 3) return;
        NSString* kind = fields[0];
        NSString* worldName = fields[1];
        NSString* name = [[fields subarrayWithRange:NSMakeRange(2, fields.count - 2)]
            componentsJoinedByString:@":"];
        if (name.length == 0) return;
        NSMutableDictionary* world = [@{ @"kind": kind.length > 0 ? kind : @"page" } mutableCopy];
        if ([kind isEqualToString:@"named"] && worldName.length > 0) world[@"name"] = worldName;
        MosaicHostedWebViewPublish(@{
            @"op": @"addReplyScriptMessageHandler",
            @"id": webViewID,
            @"name": name,
            @"world": world,
        });
    }];
}

static id MosaicHostedOrderedWebViewInit(id self, SEL selector, CGRect frame,
                                         WKWebViewConfiguration* configuration) {
    if (MosaicHostedPreviousOrderedWebViewInitIMP == NULL) return nil;
    id (*previous)(id, SEL, CGRect, WKWebViewConfiguration*) =
        (id (*)(id, SEL, CGRect, WKWebViewConfiguration*))MosaicHostedPreviousOrderedWebViewInitIMP;
    WKWebView* webView = previous(self, selector, frame, configuration);
    MosaicHostedReplayModernHandlersForWebView(webView);
    MosaicHostedReplayContentRulesForWebView(webView);
    if (webView.mosaicWebViewID.length > 0) {
        MosaicHostedWebViewPublish(@{
            @"op": @"webViewConstructionComplete",
            @"id": webView.mosaicWebViewID,
        });
    }
    return webView;
}

__attribute__((constructor))
static void MosaicHostedInstallCreationOrderingRepair(void) {
    Class webViewClass = NSClassFromString(@"WKWebView");
    if (webViewClass == Nil) return;
    Method initializer = class_getInstanceMethod(webViewClass,
        sel_registerName("initWithFrame:configuration:"));
    if (initializer == NULL) return;
    MosaicHostedPreviousOrderedWebViewInitIMP = method_getImplementation(initializer);
    method_setImplementation(initializer, (IMP)MosaicHostedOrderedWebViewInit);
}
