/*
 * Mosaic — hosted WebKit file-upload/UI capabilities bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: advertises the optional WKUIDelegate selectors implemented by the
 *         desktop guest and, when a custom upload panel exists, stages its
 *         selected URLs into the generation-scoped app group for native WebKit.
 *         If the guest does not implement the selector, the host deliberately
 *         leaves iOS WebKit's built-in file picker authoritative.
 * Changelog:
 * - 2026-08-31: harden staged upload leaf names and keep guest paths out of host messages.
 * - 2026-08-31: add capability negotiation, upload-panel forwarding and close callback.
 */

static IMP MosaicHostedPreviousSetUIDelegateIMP;

static NSArray<NSString*>* MosaicHostedUIDelegateCapabilities(id delegate) {
    if (delegate == nil) return @[];
    NSMutableArray<NSString*>* capabilities = [NSMutableArray array];
    NSDictionary<NSString*, NSString*>* selectors = @{
        @"openPanel": @"webView:runOpenPanelWithParameters:initiatedByFrame:completionHandler:",
        @"didClose": @"webViewDidClose:",
        @"createWindow": @"webView:createWebViewWithConfiguration:forNavigationAction:windowFeatures:",
    };
    [selectors enumerateKeysAndObjectsUsingBlock:^(NSString* capability, NSString* selectorName, BOOL* stop) {
        (void)stop;
        if ([delegate respondsToSelector:NSSelectorFromString(selectorName)])
            [capabilities addObject:capability];
    }];
    return capabilities;
}

static void MosaicHostedFileUploadSetUIDelegate(id self, SEL selector, id delegate) {
    if (MosaicHostedPreviousSetUIDelegateIMP != NULL) {
        ((void (*)(id, SEL, id))MosaicHostedPreviousSetUIDelegateIMP)(self, selector, delegate);
    }
    WKWebView* webView = (WKWebView*)self;
    if (webView.mosaicWebViewID.length == 0) return;
    MosaicHostedWebViewPublish(@{
        @"op": @"setUICapabilities",
        @"id": webView.mosaicWebViewID,
        @"capabilities": MosaicHostedUIDelegateCapabilities(delegate),
    });
}

static NSString* MosaicHostedUploadSafeLeaf(NSString* name) {
    NSString* candidate = name.lastPathComponent;
    if (candidate.length == 0) candidate = @"upload";
    NSCharacterSet* unsafe = [NSCharacterSet characterSetWithCharactersInString:@"/:\\"];
    NSArray<NSString*>* pieces = [candidate componentsSeparatedByCharactersInSet:unsafe];
    candidate = [pieces componentsJoinedByString:@"_"];
    while ([candidate hasPrefix:@"."]) candidate = [candidate substringFromIndex:1];
    if (candidate.length > 128) candidate = [candidate substringToIndex:128];
    return candidate.length > 0 ? candidate : @"upload";
}

static NSArray<NSString*>* MosaicHostedStageUploadURLs(WKWebView* webView, NSArray<NSURL*>* urls) {
    if (webView.mosaicWebViewID.length == 0 || urls.count == 0) return @[];
    NSString* inputKey = MosaicHostedSafeToken(MosaicHostedWebViewInputKey());
    NSString* webViewID = MosaicHostedSafeToken(webView.mosaicWebViewID);
    NSURL* root = MosaicRunnerContainerURL();
    if (inputKey.length == 0 || webViewID.length == 0 || root == nil) return @[];
    NSURL* directory = [[[[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-uploads" isDirectory:YES]
        URLByAppendingPathComponent:inputKey isDirectory:YES]
        URLByAppendingPathComponent:webViewID isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES
                                                 attributes:@{NSFilePosixPermissions: @0700}
                                                      error:nil]) return @[];

    NSMutableArray<NSString*>* staged = [NSMutableArray array];
    for (NSURL* source in urls) {
        if (![source isKindOfClass:NSURL.class] || !source.isFileURL) continue;
        NSNumber* isDirectory = nil;
        if (![source getResourceValue:&isDirectory forKey:NSURLIsDirectoryKey error:nil]) continue;
        NSString* leaf = [NSString stringWithFormat:@"%@-%@", NSUUID.UUID.UUIDString,
                          MosaicHostedUploadSafeLeaf(source.lastPathComponent)];
        NSURL* destination = [directory URLByAppendingPathComponent:leaf
                                                        isDirectory:isDirectory.boolValue];
        if (![NSFileManager.defaultManager copyItemAtURL:source toURL:destination error:nil]) continue;
        [staged addObject:[NSString stringWithFormat:@"MosaicRunner/webview-uploads/%@/%@/%@",
                           inputKey, webViewID, leaf]];
    }
    return staged;
}

static BOOL MosaicHostedHandleFileUploadPayload(NSDictionary* payload) {
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    if (![kind isEqualToString:@"webViewUIOpenPanel"] &&
        ![kind isEqualToString:@"webViewUIDidClose"]) return NO;

    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : nil;
    if (expectedKey.length == 0 || suppliedKey.length == 0 ||
        ![suppliedKey isEqualToString:expectedKey]) return YES;
    WKWebView* webView = MosaicHostedWeakWebViewLookup(payload);
    if (webView == nil) return YES;
    id delegate = webView.UIDelegate;

    if ([kind isEqualToString:@"webViewUIDidClose"]) {
        SEL selector = sel_registerName("webViewDidClose:");
        if ([delegate respondsToSelector:selector])
            ((void (*)(id, SEL, id))objc_msgSend)(delegate, selector, webView);
        return YES;
    }

    NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class]
        ? payload[@"request"] : nil;
    if (requestID.length == 0) return YES;
    SEL selector = sel_registerName(
        "webView:runOpenPanelWithParameters:initiatedByFrame:completionHandler:");
    if (![delegate respondsToSelector:selector]) {
        MosaicHostedPublishUIDecision(webView, requestID, @"urls", NSNull.null);
        return YES;
    }

    WKOpenPanelParameters* parameters = [WKOpenPanelParameters new];
    parameters.allowsMultipleSelection = [payload[@"allowsMultipleSelection"] boolValue];
    parameters.allowsDirectories = [payload[@"allowsDirectories"] boolValue];
    WKFrameInfo* frame = MosaicHostedFrameInfoFromUIPayload(payload, webView);
    void (^completion)(NSArray<NSURL*>*) = ^(NSArray<NSURL*>* urls) {
        if (urls.count == 0) {
            MosaicHostedPublishUIDecision(webView, requestID, @"urls", NSNull.null);
            return;
        }
        NSArray<NSString*>* staged = MosaicHostedStageUploadURLs(webView, urls);
        MosaicHostedPublishUIDecision(webView, requestID, @"urls",
                                      staged.count > 0 ? staged : NSNull.null);
    };
    ((void (*)(id, SEL, id, id, id, id))objc_msgSend)(
        delegate, selector, webView, parameters, frame, [completion copy]);
    return YES;
}

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (MosaicHostedHandleFileUploadPayload(payload)) return YES;
    return MosaicHostedWebViewHandleControlPayloadArtifacts(payload);
}

__attribute__((constructor))
static void MosaicHostedInstallFileUploadCapabilities(void) {
    Class webViewClass = NSClassFromString(@"WKWebView");
    if (webViewClass == Nil) return;
    Method setter = class_getInstanceMethod(webViewClass, @selector(setUIDelegate:));
    if (setter == NULL) return;
    MosaicHostedPreviousSetUIDelegateIMP = method_getImplementation(setter);
    method_setImplementation(setter, (IMP)MosaicHostedFileUploadSetUIDelegate);
}
