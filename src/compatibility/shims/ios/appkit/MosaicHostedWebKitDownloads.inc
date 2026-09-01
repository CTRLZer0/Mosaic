/*
 * Mosaic — hosted WebKit download bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: exposes WKDownload/WKDownloadDelegate semantics while native WebKit
 *         writes into a generation-scoped shared staging file. The guest then
 *         moves the completed file to the destination selected by the desktop
 *         application before delivering its completion callback.
 * Changelog:
 * - 2026-08-31: initial navigation-to-download and destination bridge.
 */

static char MosaicHostedDownloadIDKey;
static char MosaicHostedDownloadWebViewIDKey;
static char MosaicHostedDownloadOriginalRequestKey;
static char MosaicHostedDownloadDestinationKey;
static char MosaicHostedDownloadStagedRelativeKey;
static NSMutableDictionary<NSString*, WKDownload*>* MosaicHostedDownloads;

static NSMutableDictionary<NSString*, WKDownload*>* MosaicHostedDownloadRegistry(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ MosaicHostedDownloads = [NSMutableDictionary dictionary]; });
    return MosaicHostedDownloads;
}

@interface WKDownload (MosaicHostedDownloadFacade)
- (NSURLRequest*)originalRequest;
- (void)mosaic_downloadSetDelegate:(id)delegate;
@end

@implementation WKDownload (MosaicHostedDownloadFacade)
- (NSString*)mosaic_downloadID { return objc_getAssociatedObject(self, &MosaicHostedDownloadIDKey); }
- (NSString*)mosaic_downloadWebViewID { return objc_getAssociatedObject(self, &MosaicHostedDownloadWebViewIDKey); }
- (NSURLRequest*)originalRequest { return objc_getAssociatedObject(self, &MosaicHostedDownloadOriginalRequestKey); }
- (NSURL*)mosaic_downloadDestination { return objc_getAssociatedObject(self, &MosaicHostedDownloadDestinationKey); }
- (void)mosaic_setDownloadDestination:(NSURL*)url {
    objc_setAssociatedObject(self, &MosaicHostedDownloadDestinationKey, url,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
- (NSString*)mosaic_stagedRelative { return objc_getAssociatedObject(self, &MosaicHostedDownloadStagedRelativeKey); }
- (void)mosaic_setStagedRelative:(NSString*)relative {
    objc_setAssociatedObject(self, &MosaicHostedDownloadStagedRelativeKey, [relative copy],
                             OBJC_ASSOCIATION_COPY_NONATOMIC);
}
- (void)mosaic_downloadSetDelegate:(id)delegate {
    [self mosaic_downloadSetDelegate:delegate];
    NSString* downloadID = [self mosaic_downloadID];
    NSString* webViewID = [self mosaic_downloadWebViewID];
    if (downloadID.length > 0 && webViewID.length > 0 && delegate != nil) {
        MosaicHostedWebViewPublish(@{
            @"op": @"downloadDelegateAttached", @"id": webViewID,
            @"download": downloadID,
        });
    }
}
@end

static NSString* MosaicHostedDownloadSafeFilename(NSString* filename) {
    if (filename.length == 0) return @"download";
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._- "];
    NSMutableString* result = [NSMutableString stringWithCapacity:MIN(filename.length, (NSUInteger)160)];
    for (NSUInteger i = 0; i < filename.length && result.length < 160; ++i) {
        unichar c = [filename characterAtIndex:i];
        [result appendFormat:@"%C", [allowed characterIsMember:c] ? c : '_'];
    }
    return result.length > 0 ? result : @"download";
}

static NSURL* MosaicHostedCreateDownloadStagingURL(WKDownload* download,
                                                    NSString* suggestedFilename,
                                                    NSString** relativeOut) {
    NSString* inputKey = MosaicHostedSafeToken(MosaicHostedWebViewInputKey());
    NSString* downloadID = [download mosaic_downloadID];
    NSURL* root = MosaicRunnerContainerURL();
    if (inputKey.length == 0 || downloadID.length == 0 || root == nil) return nil;
    NSURL* directory = [[[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-downloads" isDirectory:YES]
        URLByAppendingPathComponent:inputKey isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES
                                                 attributes:@{NSFilePosixPermissions: @0700}
                                                      error:nil]) return nil;
    NSString* leaf = [NSString stringWithFormat:@"%@-%@-%@", downloadID,
        NSUUID.UUID.UUIDString, MosaicHostedDownloadSafeFilename(suggestedFilename)];
    NSURL* fileURL = [directory URLByAppendingPathComponent:leaf isDirectory:NO];
    if (relativeOut != NULL) {
        *relativeOut = [NSString stringWithFormat:@"MosaicRunner/webview-downloads/%@/%@",
                        inputKey, leaf];
    }
    return fileURL;
}

static BOOL MosaicHostedCommitStagedDownload(WKDownload* download, NSError** errorOut) {
    NSURL* destination = [download mosaic_downloadDestination];
    NSString* relative = [download mosaic_stagedRelative];
    NSURL* root = MosaicRunnerContainerURL();
    if (!destination.isFileURL || relative.length == 0 || root == nil) return NO;
    NSString* prefix = [NSString stringWithFormat:@"MosaicRunner/webview-downloads/%@/",
                        MosaicHostedSafeToken(MosaicHostedWebViewInputKey()) ?: @""];
    if (![relative hasPrefix:prefix]) return NO;
    NSString* leaf = [relative substringFromIndex:prefix.length];
    if (leaf.length == 0 || [leaf containsString:@"/"] || [leaf containsString:@".."]) return NO;
    NSURL* staged = [[[[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-downloads" isDirectory:YES]
        URLByAppendingPathComponent:MosaicHostedSafeToken(MosaicHostedWebViewInputKey()) isDirectory:YES]
        URLByAppendingPathComponent:leaf isDirectory:NO];
    if (![NSFileManager.defaultManager fileExistsAtPath:staged.path]) return NO;
    NSURL* parent = [destination URLByDeletingLastPathComponent];
    [NSFileManager.defaultManager createDirectoryAtURL:parent
                            withIntermediateDirectories:YES attributes:nil error:nil];
    if ([NSFileManager.defaultManager fileExistsAtPath:destination.path]) {
        if (errorOut != NULL) {
            *errorOut = [NSError errorWithDomain:@"MosaicHostedWebKit" code:31
                userInfo:@{NSLocalizedDescriptionKey: @"download destination already exists"}];
        }
        return NO;
    }
    NSError* error = nil;
    BOOL moved = [NSFileManager.defaultManager moveItemAtURL:staged toURL:destination error:&error];
    if (!moved) {
        moved = [NSFileManager.defaultManager copyItemAtURL:staged toURL:destination error:&error];
        if (moved) [NSFileManager.defaultManager removeItemAtURL:staged error:nil];
    }
    if (!moved && errorOut != NULL) *errorOut = error;
    return moved;
}

static WKDownload* MosaicHostedDownloadFromPayload(NSDictionary* payload) {
    NSString* downloadID = [payload[@"download"] isKindOfClass:NSString.class]
        ? payload[@"download"] : nil;
    if (downloadID.length == 0) return nil;
    @synchronized (MosaicHostedDownloadRegistry()) {
        return MosaicHostedDownloadRegistry()[downloadID];
    }
}

static void MosaicHostedPublishDownloadDestination(WKDownload* download,
                                                   NSString* requestID,
                                                   NSURL* destination,
                                                   NSString* suggestedFilename) {
    NSString* webViewID = [download mosaic_downloadWebViewID];
    NSString* downloadID = [download mosaic_downloadID];
    if (webViewID.length == 0 || downloadID.length == 0 || requestID.length == 0) return;
    if (!destination.isFileURL) {
        MosaicHostedWebViewPublish(@{
            @"op": @"downloadDestinationDecision", @"id": webViewID,
            @"download": downloadID, @"request": requestID, @"cancel": @YES,
        });
        return;
    }
    NSString* relative = nil;
    NSURL* stagingURL = MosaicHostedCreateDownloadStagingURL(download, suggestedFilename, &relative);
    if (stagingURL == nil || relative.length == 0) {
        MosaicHostedWebViewPublish(@{
            @"op": @"downloadDestinationDecision", @"id": webViewID,
            @"download": downloadID, @"request": requestID, @"cancel": @YES,
        });
        return;
    }
    [download mosaic_setDownloadDestination:destination];
    [download mosaic_setStagedRelative:relative];
    MosaicHostedWebViewPublish(@{
        @"op": @"downloadDestinationDecision", @"id": webViewID,
        @"download": downloadID, @"request": requestID, @"sidecar": relative,
    });
}

static BOOL MosaicHostedHandleDownloadPayload(NSDictionary* payload) {
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    if (![kind hasPrefix:@"webViewDownload"]) return NO;
    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : nil;
    if (expectedKey.length == 0 || suppliedKey.length == 0 ||
        ![suppliedKey isEqualToString:expectedKey]) return YES;

    if ([kind isEqualToString:@"webViewDownloadBegan"]) {
        NSString* downloadID = [payload[@"download"] isKindOfClass:NSString.class]
            ? payload[@"download"] : nil;
        WKWebView* webView = MosaicHostedWeakWebViewLookup(payload);
        if (downloadID.length == 0 || webView == nil) return YES;
        WKDownload* download = [WKDownload new];
        objc_setAssociatedObject(download, &MosaicHostedDownloadIDKey, downloadID,
                                 OBJC_ASSOCIATION_COPY_NONATOMIC);
        objc_setAssociatedObject(download, &MosaicHostedDownloadWebViewIDKey,
                                 webView.mosaicWebViewID, OBJC_ASSOCIATION_COPY_NONATOMIC);
        NSURLRequest* request = MosaicHostedRequestFromPayload(payload);
        objc_setAssociatedObject(download, &MosaicHostedDownloadOriginalRequestKey, request,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        @synchronized (MosaicHostedDownloadRegistry()) {
            MosaicHostedDownloadRegistry()[downloadID] = download;
        }
        id delegate = webView.navigationDelegate;
        if ([payload[@"source"] isEqualToString:@"response"]) {
            WKNavigationResponse* response = [WKNavigationResponse new];
            response.response = MosaicHostedNavigationResponseFromPayload(payload);
            response.canShowMIMEType = [payload[@"canShowMIMEType"] boolValue];
            SEL selector = sel_registerName("webView:navigationResponse:didBecomeDownload:");
            if ([delegate respondsToSelector:selector])
                ((void (*)(id, SEL, id, id, id))objc_msgSend)(delegate, selector, webView, response, download);
        } else {
            WKNavigationAction* action = [WKNavigationAction new];
            action.request = request;
            SEL selector = sel_registerName("webView:navigationAction:didBecomeDownload:");
            if ([delegate respondsToSelector:selector])
                ((void (*)(id, SEL, id, id, id))objc_msgSend)(delegate, selector, webView, action, download);
        }
        return YES;
    }

    WKDownload* download = MosaicHostedDownloadFromPayload(payload);
    if (download == nil) return YES;
    id delegate = download.delegate;

    if ([kind isEqualToString:@"webViewDownloadDestination"]) {
        NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class]
            ? payload[@"request"] : nil;
        NSString* suggested = [payload[@"suggestedFilename"] isKindOfClass:NSString.class]
            ? payload[@"suggestedFilename"] : @"download";
        NSURLResponse* response = MosaicHostedNavigationResponseFromPayload(payload);
        SEL selector = sel_registerName(
            "download:decideDestinationUsingResponse:suggestedFilename:completionHandler:");
        void (^completion)(NSURL*) = ^(NSURL* destination) {
            MosaicHostedPublishDownloadDestination(download, requestID, destination, suggested);
        };
        if ([delegate respondsToSelector:selector]) {
            ((void (*)(id, SEL, id, id, id, id))objc_msgSend)(
                delegate, selector, download, response, suggested, [completion copy]);
        } else {
            completion(nil);
        }
        return YES;
    }

    if ([kind isEqualToString:@"webViewDownloadFinished"]) {
        NSError* moveError = nil;
        if (MosaicHostedCommitStagedDownload(download, &moveError)) {
            SEL selector = sel_registerName("downloadDidFinish:");
            if ([delegate respondsToSelector:selector])
                ((void (*)(id, SEL, id))objc_msgSend)(delegate, selector, download);
        } else {
            SEL selector = sel_registerName("download:didFailWithError:resumeData:");
            NSError* error = moveError ?: [NSError errorWithDomain:@"MosaicHostedWebKit" code:32
                userInfo:@{NSLocalizedDescriptionKey: @"unable to commit staged WebKit download"}];
            if ([delegate respondsToSelector:selector])
                ((void (*)(id, SEL, id, id, id))objc_msgSend)(delegate, selector, download, error, [NSData data]);
        }
        @synchronized (MosaicHostedDownloadRegistry()) {
            [MosaicHostedDownloadRegistry() removeObjectForKey:[download mosaic_downloadID]];
        }
        return YES;
    }

    if ([kind isEqualToString:@"webViewDownloadFailed"]) {
        NSString* message = [payload[@"error"] isKindOfClass:NSString.class]
            ? payload[@"error"] : @"native WebKit download failed";
        NSData* resumeData = nil;
        NSString* resumeBase64 = [payload[@"resumeData"] isKindOfClass:NSString.class]
            ? payload[@"resumeData"] : nil;
        if (resumeBase64.length > 0)
            resumeData = [[NSData alloc] initWithBase64EncodedString:resumeBase64 options:0];
        if (resumeData == nil) resumeData = [NSData data];
        NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:33
            userInfo:@{NSLocalizedDescriptionKey: message}];
        SEL selector = sel_registerName("download:didFailWithError:resumeData:");
        if ([delegate respondsToSelector:selector])
            ((void (*)(id, SEL, id, id, id))objc_msgSend)(delegate, selector, download, error, resumeData);
        @synchronized (MosaicHostedDownloadRegistry()) {
            [MosaicHostedDownloadRegistry() removeObjectForKey:[download mosaic_downloadID]];
        }
        return YES;
    }
    return YES;
}

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (MosaicHostedHandleDownloadPayload(payload)) return YES;
    return MosaicHostedWebViewHandleControlPayloadModernJavaScript(payload);
}

__attribute__((constructor))
static void MosaicHostedInstallDownloadContracts(void) {
    Class downloadClass = NSClassFromString(@"WKDownload");
    if (downloadClass != Nil) {
        MosaicHostedInstallExchange(downloadClass, @selector(setDelegate:),
                                    @selector(mosaic_downloadSetDelegate:));
    }
}
