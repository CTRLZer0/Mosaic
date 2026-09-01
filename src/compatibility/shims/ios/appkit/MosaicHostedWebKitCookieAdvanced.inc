/*
 * Mosaic — hosted WebKit advanced cookie-store bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: adds weak cookie observers, cookie policy, URL-filtered reads and
 *         batch writes while keeping the native WKHTTPCookieStore authoritative.
 * Changelog:
 * - 2026-08-31: add observer/policy/batch/URL-filtered cookie contracts.
 */

static char MosaicHostedCookieObserversKey;
static char MosaicHostedCookieAdvancedCallbacksKey;

@interface WKHTTPCookieStore (MosaicHostedAdvancedDeclarations)
- (NSString*)mosaic_cookieWebViewID;
- (void)mosaic_attachWebViewID:(NSString*)webViewID;
@end

static NSHashTable* MosaicHostedCookieObservers(WKHTTPCookieStore* store) {
    NSHashTable* observers = objc_getAssociatedObject(store, &MosaicHostedCookieObserversKey);
    if (observers == nil) {
        observers = [NSHashTable weakObjectsHashTable];
        objc_setAssociatedObject(store, &MosaicHostedCookieObserversKey, observers,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return observers;
}

static NSMutableDictionary<NSString*, NSDictionary*>*
MosaicHostedCookieAdvancedCallbacks(WKHTTPCookieStore* store) {
    NSMutableDictionary* callbacks = objc_getAssociatedObject(store,
        &MosaicHostedCookieAdvancedCallbacksKey);
    if (callbacks == nil) {
        callbacks = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(store, &MosaicHostedCookieAdvancedCallbacksKey, callbacks,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return callbacks;
}

static NSArray* MosaicHostedCookiesFromRecords(NSArray* records) {
    NSMutableArray<NSHTTPCookie*>* cookies = [NSMutableArray array];
    for (id record in records) {
        NSHTTPCookie* cookie = MosaicHostedCookieFromPayload(record);
        if (cookie != nil) [cookies addObject:cookie];
    }
    return cookies;
}

@interface WKHTTPCookieStore (MosaicHostedAdvancedCookieStore)
- (void)addObserver:(id)observer;
- (void)removeObserver:(id)observer;
- (void)getCookiePolicy:(void (^)(NSInteger))completionHandler;
- (void)setCookiePolicy:(NSInteger)policy completionHandler:(void (^)(void))completionHandler;
- (void)setCookies:(NSArray<NSHTTPCookie*>*)cookies completionHandler:(void (^)(void))completionHandler;
- (void)getCookiesForURL:(NSURL*)url completionHandler:(void (^)(NSArray<NSHTTPCookie*>*))completionHandler;
- (void)mosaic_advancedAttachWebViewID:(NSString*)webViewID;
@end

@implementation WKHTTPCookieStore (MosaicHostedAdvancedCookieStore)
- (void)addObserver:(id)observer {
    if (observer == nil) return;
    NSHashTable* observers = MosaicHostedCookieObservers(self);
    BOOL wasEmpty = observers.count == 0;
    [observers addObject:observer];
    NSString* webViewID = [self mosaic_cookieWebViewID];
    if (wasEmpty && webViewID.length > 0) {
        MosaicHostedWebViewPublish(@{
            @"op": @"cookieObserve", @"id": webViewID, @"enabled": @YES,
        });
    }
}
- (void)removeObserver:(id)observer {
    if (observer == nil) return;
    NSHashTable* observers = MosaicHostedCookieObservers(self);
    [observers removeObject:observer];
    NSString* webViewID = [self mosaic_cookieWebViewID];
    if (observers.count == 0 && webViewID.length > 0) {
        MosaicHostedWebViewPublish(@{
            @"op": @"cookieObserve", @"id": webViewID, @"enabled": @NO,
        });
    }
}
- (void)getCookiePolicy:(void (^)(NSInteger))completionHandler {
    NSString* webViewID = [self mosaic_cookieWebViewID];
    if (webViewID.length == 0) {
        if (completionHandler) completionHandler(0);
        return;
    }
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil) {
        MosaicHostedCookieAdvancedCallbacks(self)[requestID] = @{
            @"kind": @"policy", @"block": [completionHandler copy],
        };
    }
    MosaicHostedWebViewPublish(@{
        @"op": @"cookieGetPolicy", @"id": webViewID, @"request": requestID,
    });
}
- (void)setCookiePolicy:(NSInteger)policy completionHandler:(void (^)(void))completionHandler {
    NSString* webViewID = [self mosaic_cookieWebViewID];
    if (webViewID.length == 0) {
        if (completionHandler) completionHandler();
        return;
    }
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil) {
        MosaicHostedCookieAdvancedCallbacks(self)[requestID] = @{
            @"kind": @"ack", @"block": [completionHandler copy],
        };
    }
    MosaicHostedWebViewPublish(@{
        @"op": @"cookieSetPolicy", @"id": webViewID, @"request": requestID,
        @"policy": @(policy),
    });
}
- (void)setCookies:(NSArray<NSHTTPCookie*>*)cookies completionHandler:(void (^)(void))completionHandler {
    NSString* webViewID = [self mosaic_cookieWebViewID];
    if (webViewID.length == 0) {
        __block NSUInteger remaining = cookies.count;
        if (remaining == 0) { if (completionHandler) completionHandler(); return; }
        for (NSHTTPCookie* cookie in cookies) {
            [self setCookie:cookie completionHandler:^{
                if (--remaining == 0 && completionHandler) completionHandler();
            }];
        }
        return;
    }
    NSMutableArray* records = [NSMutableArray array];
    for (id cookie in cookies) {
        if ([cookie isKindOfClass:NSHTTPCookie.class]) [records addObject:MosaicHostedCookiePayload(cookie)];
    }
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil) {
        MosaicHostedCookieAdvancedCallbacks(self)[requestID] = @{
            @"kind": @"ack", @"block": [completionHandler copy],
        };
    }
    MosaicHostedWebViewPublish(@{
        @"op": @"cookieSetMany", @"id": webViewID, @"request": requestID,
        @"cookies": records,
    });
}
- (void)getCookiesForURL:(NSURL*)url completionHandler:(void (^)(NSArray<NSHTTPCookie*>*))completionHandler {
    NSString* webViewID = [self mosaic_cookieWebViewID];
    if (webViewID.length == 0 || url == nil) {
        if (completionHandler) completionHandler(@[]);
        return;
    }
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil) {
        MosaicHostedCookieAdvancedCallbacks(self)[requestID] = @{
            @"kind": @"cookies", @"block": [completionHandler copy],
        };
    }
    MosaicHostedWebViewPublish(@{
        @"op": @"cookieGetForURL", @"id": webViewID, @"request": requestID,
        @"url": url.absoluteString ?: @"",
    });
}
- (void)mosaic_advancedAttachWebViewID:(NSString*)webViewID {
    [self mosaic_advancedAttachWebViewID:webViewID];
    if (webViewID.length > 0 && MosaicHostedCookieObservers(self).count > 0) {
        MosaicHostedWebViewPublish(@{
            @"op": @"cookieObserve", @"id": webViewID, @"enabled": @YES,
        });
    }
}
@end

static BOOL MosaicHostedHandleAdvancedCookiePayload(NSDictionary* payload) {
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    BOOL result = [kind isEqualToString:@"webViewCookiePolicyResult"] ||
        [kind isEqualToString:@"webViewCookieAdvancedAck"] ||
        [kind isEqualToString:@"webViewCookieURLResult"] ||
        [kind isEqualToString:@"webViewCookiesDidChange"];
    if (!result) return NO;
    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : nil;
    if (expectedKey.length == 0 || suppliedKey.length == 0 ||
        ![suppliedKey isEqualToString:expectedKey]) return YES;
    WKWebView* webView = MosaicHostedWeakWebViewLookup(payload);
    if (webView == nil) return YES;
    WKHTTPCookieStore* store = webView.configuration.websiteDataStore.httpCookieStore;
    if ([kind isEqualToString:@"webViewCookiesDidChange"]) {
        for (id observer in MosaicHostedCookieObservers(store).allObjects) {
            SEL selector = sel_registerName("cookiesDidChangeInCookieStore:");
            if ([observer respondsToSelector:selector])
                ((void (*)(id, SEL, id))objc_msgSend)(observer, selector, store);
        }
        return YES;
    }
    NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class]
        ? payload[@"request"] : nil;
    NSDictionary* callback = requestID.length > 0
        ? MosaicHostedCookieAdvancedCallbacks(store)[requestID] : nil;
    if (callback == nil) return YES;
    [MosaicHostedCookieAdvancedCallbacks(store) removeObjectForKey:requestID];
    NSString* callbackKind = callback[@"kind"];
    if ([callbackKind isEqualToString:@"policy"]) {
        void (^block)(NSInteger) = callback[@"block"];
        if (block) block([payload[@"policy"] integerValue]);
    } else if ([callbackKind isEqualToString:@"cookies"]) {
        NSArray* records = [payload[@"cookies"] isKindOfClass:NSArray.class] ? payload[@"cookies"] : @[];
        void (^block)(NSArray*) = callback[@"block"];
        if (block) block(MosaicHostedCookiesFromRecords(records));
    } else {
        void (^block)(void) = callback[@"block"];
        if (block) block();
    }
    return YES;
}

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (MosaicHostedHandleAdvancedCookiePayload(payload)) return YES;
    return MosaicHostedWebViewHandleControlPayloadContentRules(payload);
}

__attribute__((constructor))
static void MosaicHostedInstallAdvancedCookieContracts(void) {
    Class cookieClass = NSClassFromString(@"WKHTTPCookieStore");
    if (cookieClass == Nil) return;
    Method attach = class_getInstanceMethod(cookieClass, @selector(mosaic_attachWebViewID:));
    Method advanced = class_getInstanceMethod(cookieClass, @selector(mosaic_advancedAttachWebViewID:));
    if (attach != NULL && advanced != NULL) method_exchangeImplementations(attach, advanced);
}
