/*
 * Mosaic — hosted WebKit artifact bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: forwards data-producing WebKit utilities such as PDF and web-archive
 *         generation to native iPadOS WebKit and transfers only the resulting
 *         bytes through a generation-scoped sidecar.
 * Changelog:
 * - 2026-08-31: initial createPDF and createWebArchiveData support.
 */

static char MosaicHostedArtifactCallbacksKey;

@interface WKPDFConfiguration : NSObject
@property(nonatomic, assign) CGRect rect;
@end
@implementation WKPDFConfiguration
@end

static NSMutableDictionary<NSString*, id>* MosaicHostedArtifactCallbacks(WKWebView* webView) {
    NSMutableDictionary* callbacks = objc_getAssociatedObject(webView, &MosaicHostedArtifactCallbacksKey);
    if (callbacks == nil) {
        callbacks = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(webView, &MosaicHostedArtifactCallbacksKey, callbacks,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return callbacks;
}

static NSData* MosaicHostedReadArtifactSidecar(NSString* relative, NSUInteger expectedLength) {
    NSString* inputKey = MosaicHostedSafeToken(MosaicHostedWebViewInputKey());
    if (inputKey.length == 0 || relative.length == 0) return nil;
    NSString* prefix = [NSString stringWithFormat:@"MosaicRunner/webview-artifacts/%@/", inputKey];
    if (![relative hasPrefix:prefix]) return nil;
    NSString* leaf = [relative substringFromIndex:prefix.length];
    if (leaf.length == 0 || [leaf containsString:@"/"] || [leaf containsString:@".."] ||
        ![leaf.pathExtension isEqualToString:@"bin"]) return nil;
    NSURL* root = MosaicRunnerContainerURL();
    if (root == nil) return nil;
    NSURL* fileURL = [[[[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-artifacts" isDirectory:YES]
        URLByAppendingPathComponent:inputKey isDirectory:YES]
        URLByAppendingPathComponent:leaf isDirectory:NO];
    NSData* data = [NSData dataWithContentsOfURL:fileURL options:NSDataReadingMappedIfSafe error:nil];
    if (data == nil || (expectedLength > 0 && data.length != expectedLength)) return nil;
    [NSFileManager.defaultManager removeItemAtURL:fileURL error:nil];
    return data;
}

@interface WKWebView (MosaicHostedArtifacts)
- (void)createPDFWithConfiguration:(WKPDFConfiguration*)configuration
                 completionHandler:(void (^)(NSData*, NSError*))completionHandler;
- (void)createWebArchiveDataWithCompletionHandler:(void (^)(NSData*, NSError*))completionHandler;
@end

@implementation WKWebView (MosaicHostedArtifacts)
- (void)createPDFWithConfiguration:(WKPDFConfiguration*)configuration
                 completionHandler:(void (^)(NSData*, NSError*))completionHandler {
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil) MosaicHostedArtifactCallbacks(self)[requestID] = [completionHandler copy];
    CGRect rect = configuration != nil ? configuration.rect : CGRectZero;
    MosaicHostedWebViewPublish(@{
        @"op": @"createPDF", @"id": self.mosaicWebViewID ?: @"", @"request": requestID,
        @"rect": @{ @"x": @(rect.origin.x), @"y": @(rect.origin.y),
                     @"width": @(rect.size.width), @"height": @(rect.size.height) },
    });
}
- (void)createWebArchiveDataWithCompletionHandler:(void (^)(NSData*, NSError*))completionHandler {
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil) MosaicHostedArtifactCallbacks(self)[requestID] = [completionHandler copy];
    MosaicHostedWebViewPublish(@{
        @"op": @"createWebArchive", @"id": self.mosaicWebViewID ?: @"", @"request": requestID,
    });
}
@end

static BOOL MosaicHostedHandleArtifactPayload(NSDictionary* payload) {
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    if (![kind isEqualToString:@"webViewArtifactResult"]) return NO;
    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : nil;
    if (expectedKey.length == 0 || suppliedKey.length == 0 ||
        ![suppliedKey isEqualToString:expectedKey]) return YES;
    WKWebView* webView = MosaicHostedWeakWebViewLookup(payload);
    NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class] ? payload[@"request"] : nil;
    if (webView == nil || requestID.length == 0) return YES;
    void (^completion)(NSData*, NSError*) = MosaicHostedArtifactCallbacks(webView)[requestID];
    if (completion == nil) return YES;
    [MosaicHostedArtifactCallbacks(webView) removeObjectForKey:requestID];
    NSString* relative = [payload[@"sidecar"] isKindOfClass:NSString.class] ? payload[@"sidecar"] : nil;
    NSData* data = relative.length > 0
        ? MosaicHostedReadArtifactSidecar(relative, [payload[@"length"] unsignedIntegerValue]) : nil;
    NSString* errorText = [payload[@"error"] isKindOfClass:NSString.class] ? payload[@"error"] : nil;
    NSError* error = errorText.length > 0
        ? [NSError errorWithDomain:@"MosaicHostedWebKit" code:61
                          userInfo:@{NSLocalizedDescriptionKey: errorText}] : nil;
    if (data == nil && error == nil) {
        error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:62
            userInfo:@{NSLocalizedDescriptionKey: @"native WebKit artifact sidecar is unavailable"}];
    }
    completion(data, error);
    return YES;
}

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (MosaicHostedHandleArtifactPayload(payload)) return YES;
    return MosaicHostedWebViewHandleControlPayloadNavigation(payload);
}
