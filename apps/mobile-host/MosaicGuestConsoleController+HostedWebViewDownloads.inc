/*
 * Mosaic — hosted native WebKit download provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: preserves WKDownload delegate semantics across the guest boundary.
 *         Native WebKit writes only to a generation-scoped app-group staging
 *         URL selected by Mosaic; the guest commits it to its requested path.
 * Changelog:
 * - 2026-08-31: initial download lifecycle and destination provider.
 */

static char MosaicHostedNativeDownloadsKey;
static char MosaicHostedNativeDownloadDelegatesKey;
static char MosaicHostedDownloadDestinationCallbacksKey;
static const NSTimeInterval MosaicHostedDownloadDestinationTimeout = 30.0;

static NSMutableDictionary* MosaicHostedNativeDownloads(MOSAICHostedWebViewState* state) {
    NSMutableDictionary* map = objc_getAssociatedObject(state, &MosaicHostedNativeDownloadsKey);
    if (map == nil) {
        map = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(state, &MosaicHostedNativeDownloadsKey, map,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return map;
}
static NSMutableDictionary* MosaicHostedNativeDownloadDelegates(MOSAICHostedWebViewState* state) {
    NSMutableDictionary* map = objc_getAssociatedObject(state, &MosaicHostedNativeDownloadDelegatesKey);
    if (map == nil) {
        map = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(state, &MosaicHostedNativeDownloadDelegatesKey, map,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return map;
}
static NSMutableDictionary* MosaicHostedDownloadDestinationCallbacks(MOSAICHostedWebViewState* state) {
    NSMutableDictionary* map = objc_getAssociatedObject(state, &MosaicHostedDownloadDestinationCallbacksKey);
    if (map == nil) {
        map = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(state, &MosaicHostedDownloadDestinationCallbacksKey, map,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return map;
}

static NSDictionary* MosaicHostedDownloadResponsePayload(id responseObject) {
    id nativeResponse = MosaicHostedSend0(responseObject, "response");
    if (nativeResponse == nil) nativeResponse = responseObject;
    NSMutableDictionary* payload = [NSMutableDictionary dictionary];
    NSURL* url = MosaicHostedSend0(nativeResponse, "URL");
    if (url.absoluteString.length > 0) payload[@"url"] = url.absoluteString;
    id mime = MosaicHostedSend0(nativeResponse, "MIMEType");
    if ([mime isKindOfClass:NSString.class]) payload[@"mime"] = mime;
    if ([nativeResponse isKindOfClass:NSHTTPURLResponse.class]) {
        NSHTTPURLResponse* http = nativeResponse;
        payload[@"status"] = @(http.statusCode);
        if (http.allHeaderFields.count > 0) payload[@"headers"] = http.allHeaderFields;
    }
    SEL canShowSelector = sel_registerName("canShowMIMEType");
    if ([responseObject respondsToSelector:canShowSelector]) {
        BOOL canShow = ((BOOL (*)(id, SEL))objc_msgSend)(responseObject, canShowSelector);
        payload[@"canShowMIMEType"] = @(canShow);
    }
    return payload;
}

static NSURL* MosaicHostedDownloadStagingURL(MOSAICHostedWebViewState* state,
                                             NSString* relative) {
    if (state.inputKey.length == 0 || relative.length == 0) return nil;
    NSString* prefix = [NSString stringWithFormat:@"MosaicRunner/webview-downloads/%@/", state.inputKey];
    if (![relative hasPrefix:prefix]) return nil;
    NSString* leaf = [relative substringFromIndex:prefix.length];
    if (leaf.length == 0 || [leaf containsString:@"/"] || [leaf containsString:@".."]) return nil;
    NSString* appGroup = MOSAICRunnerAppGroupForInputKey(state.inputKey);
    NSURL* root = appGroup.length > 0
        ? [NSFileManager.defaultManager containerURLForSecurityApplicationGroupIdentifier:appGroup] : nil;
    if (root == nil) return nil;
    NSURL* directory = [[[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-downloads" isDirectory:YES]
        URLByAppendingPathComponent:state.inputKey isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES
                                                 attributes:@{NSFilePosixPermissions: @0700}
                                                      error:nil]) return nil;
    return [directory URLByAppendingPathComponent:leaf isDirectory:NO];
}

@class MOSAICHostedDownloadDelegate;
@interface MOSAICHostedDownloadDelegate : NSObject
@property(nonatomic, weak) MOSAICHostedWebViewState* state;
@property(nonatomic, copy) NSString* downloadID;
@end

@implementation MOSAICHostedDownloadDelegate
- (void)download:(id)download
        decideDestinationUsingResponse:(id)response
        suggestedFilename:(NSString*)suggestedFilename
        completionHandler:(void (^)(NSURL*))completionHandler {
    (void)download;
    MOSAICHostedWebViewState* state = self.state;
    if (state == nil || completionHandler == nil) {
        if (completionHandler) completionHandler(nil);
        return;
    }
    NSString* requestID = NSUUID.UUID.UUIDString;
    MosaicHostedDownloadDestinationCallbacks(state)[requestID] = [completionHandler copy];
    NSMutableDictionary* event = [@{
        @"kind": @"webViewDownloadDestination",
        @"download": self.downloadID ?: @"",
        @"request": requestID,
        @"suggestedFilename": suggestedFilename ?: @"download",
    } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedDownloadResponsePayload(response)];
    if (!MosaicHostedSendGuestEvent(state, event)) {
        [MosaicHostedDownloadDestinationCallbacks(state) removeObjectForKey:requestID];
        completionHandler(nil);
        return;
    }
    __weak MOSAICHostedWebViewState* weakState = state;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                 (int64_t)(MosaicHostedDownloadDestinationTimeout * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        MOSAICHostedWebViewState* strongState = weakState;
        void (^pending)(NSURL*) = requestID.length > 0
            ? MosaicHostedDownloadDestinationCallbacks(strongState)[requestID] : nil;
        if (pending == nil) return;
        [MosaicHostedDownloadDestinationCallbacks(strongState) removeObjectForKey:requestID];
        pending(nil);
    });
}

- (void)downloadDidFinish:(id)download {
    (void)download;
    MOSAICHostedWebViewState* state = self.state;
    if (state == nil) return;
    MosaicHostedSendGuestEvent(state, [@{
        @"kind": @"webViewDownloadFinished", @"download": self.downloadID ?: @"",
    } mutableCopy]);
    [MosaicHostedNativeDownloads(state) removeObjectForKey:self.downloadID ?: @""];
    [MosaicHostedNativeDownloadDelegates(state) removeObjectForKey:self.downloadID ?: @""];
}

- (void)download:(id)download didFailWithError:(NSError*)error resumeData:(NSData*)resumeData {
    (void)download;
    MOSAICHostedWebViewState* state = self.state;
    if (state == nil) return;
    NSMutableDictionary* event = [@{
        @"kind": @"webViewDownloadFailed",
        @"download": self.downloadID ?: @"",
        @"error": error.localizedDescription ?: @"native WebKit download failed",
    } mutableCopy];
    if (resumeData.length > 0 && resumeData.length <= 64 * 1024)
        event[@"resumeData"] = [resumeData base64EncodedStringWithOptions:0];
    MosaicHostedSendGuestEvent(state, event);
    [MosaicHostedNativeDownloads(state) removeObjectForKey:self.downloadID ?: @""];
    [MosaicHostedNativeDownloadDelegates(state) removeObjectForKey:self.downloadID ?: @""];
}
@end

static void MosaicHostedBeginNativeDownload(MOSAICHostedNavigationDelegate* navigationDelegate,
                                            id sourceObject,
                                            id nativeDownload,
                                            NSString* sourceKind) {
    MOSAICHostedWebViewState* state = navigationDelegate.state;
    if (state == nil || nativeDownload == nil) return;
    NSString* downloadID = NSUUID.UUID.UUIDString;
    MosaicHostedNativeDownloads(state)[downloadID] = nativeDownload;
    NSURLRequest* request = nil;
    if ([sourceKind isEqualToString:@"action"])
        request = MosaicHostedSend0(sourceObject, "request");
    if (request == nil) request = MosaicHostedSend0(nativeDownload, "originalRequest");
    NSMutableDictionary* event = [@{
        @"kind": @"webViewDownloadBegan", @"download": downloadID,
        @"source": sourceKind ?: @"action",
    } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedRequestPayload(request)];
    if ([sourceKind isEqualToString:@"response"])
        [event addEntriesFromDictionary:MosaicHostedDownloadResponsePayload(sourceObject)];
    if (!MosaicHostedSendGuestEvent(state, event))
        [MosaicHostedNativeDownloads(state) removeObjectForKey:downloadID];
}

@implementation MOSAICHostedNavigationDelegate (MosaicHostedDownloads)
- (void)webView:(id)webView navigationAction:(id)action didBecomeDownload:(id)download {
    (void)webView;
    MosaicHostedBeginNativeDownload(self, action, download, @"action");
}
- (void)webView:(id)webView navigationResponse:(id)response didBecomeDownload:(id)download {
    (void)webView;
    MosaicHostedBeginNativeDownload(self, response, download, @"response");
}
@end

@interface MOSAICHostedWebViewManager (MosaicHostedDownloadProvider)
- (void)mosaic_downloadHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedDownloadProvider)
- (void)mosaic_downloadHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    if (![op isEqualToString:@"downloadDelegateAttached"] &&
        ![op isEqualToString:@"downloadDestinationDecision"]) {
        [self mosaic_downloadHandleRecord:record];
        return;
    }
    MOSAICHostedWebViewState* state = [self stateForRecord:record];
    NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class] ? record[@"inputKey"] : nil;
    NSString* downloadID = [record[@"download"] isKindOfClass:NSString.class]
        ? record[@"download"] : nil;
    if (state == nil || inputKey.length == 0 || ![inputKey isEqualToString:state.inputKey] ||
        downloadID.length == 0) return;

    if ([op isEqualToString:@"downloadDelegateAttached"]) {
        id nativeDownload = MosaicHostedNativeDownloads(state)[downloadID];
        if (nativeDownload == nil || MosaicHostedNativeDownloadDelegates(state)[downloadID] != nil) return;
        MOSAICHostedDownloadDelegate* delegate = [MOSAICHostedDownloadDelegate new];
        delegate.state = state;
        delegate.downloadID = downloadID;
        SEL selector = sel_registerName("setDelegate:");
        if (![nativeDownload respondsToSelector:selector]) return;
        ((void (*)(id, SEL, id))objc_msgSend)(nativeDownload, selector, delegate);
        MosaicHostedNativeDownloadDelegates(state)[downloadID] = delegate;
        return;
    }

    NSString* requestID = [record[@"request"] isKindOfClass:NSString.class]
        ? record[@"request"] : nil;
    void (^completion)(NSURL*) = requestID.length > 0
        ? MosaicHostedDownloadDestinationCallbacks(state)[requestID] : nil;
    if (completion == nil) return;
    [MosaicHostedDownloadDestinationCallbacks(state) removeObjectForKey:requestID];
    if ([record[@"cancel"] boolValue]) {
        completion(nil);
        return;
    }
    NSString* relative = [record[@"sidecar"] isKindOfClass:NSString.class]
        ? record[@"sidecar"] : nil;
    completion(MosaicHostedDownloadStagingURL(state, relative));
}
@end

__attribute__((constructor))
static void MosaicHostedInstallDownloadProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass, @selector(mosaic_downloadHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
