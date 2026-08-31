/*
 * Mosaic — hosted WebKit find-in-page bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: exposes WKFindConfiguration/WKFindResult and forwards page search to
 *         the native iPadOS WKWebView instead of implementing DOM text search.
 * Changelog:
 * - 2026-08-31: initial native find-in-page support.
 */

static char MosaicHostedFindCallbacksKey;

@interface WKFindConfiguration : NSObject
@property(nonatomic, assign) BOOL backwards;
@property(nonatomic, assign) BOOL caseSensitive;
@property(nonatomic, assign) BOOL wraps;
@end
@implementation WKFindConfiguration
- (instancetype)init {
    self = [super init];
    if (self) _wraps = YES;
    return self;
}
@end

@interface WKFindResult : NSObject
@property(nonatomic, assign) BOOL matchFound;
@end
@implementation WKFindResult
@end

static NSMutableDictionary<NSString*, id>* MosaicHostedFindCallbacks(WKWebView* webView) {
    NSMutableDictionary* callbacks = objc_getAssociatedObject(webView, &MosaicHostedFindCallbacksKey);
    if (callbacks == nil) {
        callbacks = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(webView, &MosaicHostedFindCallbacksKey, callbacks,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return callbacks;
}

@interface WKWebView (MosaicHostedFind)
- (void)findString:(NSString*)string
 withConfiguration:(WKFindConfiguration*)configuration
 completionHandler:(void (^)(WKFindResult*))completionHandler;
@end

@implementation WKWebView (MosaicHostedFind)
- (void)findString:(NSString*)string
 withConfiguration:(WKFindConfiguration*)configuration
 completionHandler:(void (^)(WKFindResult*))completionHandler {
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil) MosaicHostedFindCallbacks(self)[requestID] = [completionHandler copy];
    WKFindConfiguration* options = configuration ?: [WKFindConfiguration new];
    MosaicHostedWebViewPublish(@{
        @"op": @"findString",
        @"id": self.mosaicWebViewID ?: @"",
        @"request": requestID,
        @"string": string ?: @"",
        @"backwards": @(options.backwards),
        @"caseSensitive": @(options.caseSensitive),
        @"wraps": @(options.wraps),
    });
}
@end

static BOOL MosaicHostedHandleFindPayload(NSDictionary* payload) {
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    if (![kind isEqualToString:@"webViewFindResult"]) return NO;
    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : nil;
    if (expectedKey.length == 0 || suppliedKey.length == 0 ||
        ![suppliedKey isEqualToString:expectedKey]) return YES;
    WKWebView* webView = MosaicHostedWeakWebViewLookup(payload);
    NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class]
        ? payload[@"request"] : nil;
    if (webView == nil || requestID.length == 0) return YES;
    void (^completion)(WKFindResult*) = MosaicHostedFindCallbacks(webView)[requestID];
    if (completion == nil) return YES;
    [MosaicHostedFindCallbacks(webView) removeObjectForKey:requestID];
    WKFindResult* result = [WKFindResult new];
    result.matchFound = [payload[@"matchFound"] boolValue];
    completion(result);
    return YES;
}

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (MosaicHostedHandleFindPayload(payload)) return YES;
    return MosaicHostedWebViewHandleControlPayloadFileUpload(payload);
}
