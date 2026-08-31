/*
 * Mosaic — hosted WebKit new-window bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: preserves WKUIDelegate's synchronous child-WebView contract without
 *         inventing a second browser path. The host tags the exact native
 *         WKWebViewConfiguration with an opaque token; a child guest facade
 *         created with that proxy publishes the token back during its normal
 *         construction transaction.
 * Changelog:
 * - 2026-08-31: preserve explicit WKProcessPool sharing in child proxies.
 * - 2026-08-31: add generation-bound createWebViewWithConfiguration forwarding.
 */

static char MosaicHostedNativeConfigurationTokenKey;
static IMP MosaicHostedPreviousNewWindowInitIMP;

static void MosaicHostedSetNativeConfigurationToken(WKWebViewConfiguration* configuration,
                                                     NSString* token) {
    if (configuration == nil) return;
    objc_setAssociatedObject(configuration, &MosaicHostedNativeConfigurationTokenKey,
                             token.length > 0 ? [token copy] : nil,
                             OBJC_ASSOCIATION_COPY_NONATOMIC);
}

static NSString* MosaicHostedNativeConfigurationToken(WKWebViewConfiguration* configuration) {
    id token = configuration != nil
        ? objc_getAssociatedObject(configuration, &MosaicHostedNativeConfigurationTokenKey) : nil;
    return [token isKindOfClass:NSString.class] ? token : nil;
}

static WKWebViewConfiguration* MosaicHostedInheritedChildConfiguration(
    WKWebView* opener, NSString* token) {
    WKWebViewConfiguration* configuration = [WKWebViewConfiguration new];
    WKWebViewConfiguration* source = opener.configuration;
    if (source != nil) {
        configuration.userContentController = source.userContentController;
        configuration.preferences = source.preferences;
        configuration.defaultWebpagePreferences = source.defaultWebpagePreferences;
        configuration.websiteDataStore = source.websiteDataStore;
        configuration.processPool = source.processPool;
        configuration.mosaicSchemeHandlers = [source.mosaicSchemeHandlers mutableCopy] ?:
            [NSMutableDictionary dictionary];
        configuration.mosaicValues = [source.mosaicValues mutableCopy] ?:
            [NSMutableDictionary dictionary];
    }
    MosaicHostedSetNativeConfigurationToken(configuration, token);
    return configuration;
}

static WKWindowFeatures* MosaicHostedWindowFeaturesFromPayload(NSDictionary* payload) {
    WKWindowFeatures* features = [WKWindowFeatures new];
    NSDictionary* source = [payload[@"windowFeatures"] isKindOfClass:NSDictionary.class]
        ? payload[@"windowFeatures"] : @{};
    for (NSString* key in @[ @"width", @"height", @"x", @"y", @"allowsResizing" ]) {
        id value = source[key];
        if ([value isKindOfClass:NSNumber.class]) [features setValue:value forKey:key];
    }
    return features;
}

static BOOL MosaicHostedHandleNewWindowPayload(NSDictionary* payload) {
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    if (![kind isEqualToString:@"webViewUICreateWindow"]) return NO;

    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : nil;
    if (expectedKey.length == 0 || suppliedKey.length == 0 ||
        ![suppliedKey isEqualToString:expectedKey]) return YES;

    WKWebView* opener = MosaicHostedWeakWebViewLookup(payload);
    NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class]
        ? payload[@"request"] : nil;
    NSString* token = [payload[@"configurationToken"] isKindOfClass:NSString.class]
        ? payload[@"configurationToken"] : nil;
    if (opener == nil || requestID.length == 0 || token.length == 0) return YES;

    id delegate = opener.UIDelegate;
    SEL selector = sel_registerName(
        "webView:createWebViewWithConfiguration:forNavigationAction:windowFeatures:");
    if (![delegate respondsToSelector:selector]) {
        MosaicHostedPublishUIDecision(opener, requestID, @"webView", NSNull.null);
        return YES;
    }

    WKWebViewConfiguration* configuration =
        MosaicHostedInheritedChildConfiguration(opener, token);
    WKNavigationAction* action = [WKNavigationAction new];
    action.request = MosaicHostedRequestFromPayload(payload);
    action.shouldPerformDownload = [payload[@"shouldPerformDownload"] boolValue];
    WKWindowFeatures* features = MosaicHostedWindowFeaturesFromPayload(payload);

    WKWebView* child = ((id (*)(id, SEL, id, id, id, id))objc_msgSend)(
        delegate, selector, opener, configuration, action, features);
    NSString* childID = [child isKindOfClass:WKWebView.class] ? child.mosaicWebViewID : nil;
    MosaicHostedPublishUIDecision(
        opener, requestID, @"webView",
        childID.length > 0 ? @{ @"webViewID": childID } : NSNull.null);
    return YES;
}

static id MosaicHostedNewWindowInit(id self, SEL selector, CGRect frame,
                                    WKWebViewConfiguration* configuration) {
    if (MosaicHostedPreviousNewWindowInitIMP == NULL) return nil;
    id (*previous)(id, SEL, CGRect, WKWebViewConfiguration*) =
        (id (*)(id, SEL, CGRect, WKWebViewConfiguration*))MosaicHostedPreviousNewWindowInitIMP;
    WKWebView* webView = previous(self, selector, frame, configuration);
    NSString* token = MosaicHostedNativeConfigurationToken(configuration);
    if (webView.mosaicWebViewID.length > 0 && token.length > 0) {
        MosaicHostedWebViewPublish(@{
            @"op": @"hostConfigurationToken",
            @"id": webView.mosaicWebViewID,
            @"configurationToken": token,
        });
    }
    return webView;
}

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (MosaicHostedHandleNewWindowPayload(payload)) return YES;
    return MosaicHostedWebViewHandleControlPayloadWebsiteData(payload);
}

__attribute__((constructor))
static void MosaicHostedInstallNewWindowContracts(void) {
    Class webViewClass = NSClassFromString(@"WKWebView");
    if (webViewClass == Nil) return;
    Method initializer = class_getInstanceMethod(
        webViewClass, sel_registerName("initWithFrame:configuration:"));
    if (initializer == NULL) return;
    MosaicHostedPreviousNewWindowInitIMP = method_getImplementation(initializer);
    method_setImplementation(initializer, (IMP)MosaicHostedNewWindowInit);
}
