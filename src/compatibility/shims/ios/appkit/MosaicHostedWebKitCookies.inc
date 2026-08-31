/*
 * Mosaic — hosted WebKit native data-store bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: keeps Wry's desktop WKWebsiteDataStore/WKHTTPCookieStore ABI in the
 *         guest while making the host WKWebsiteDataStore the only persistent
 *         source of truth for browsing data and cookies.
 * Changelog:
 * - 2026-08-31: forward cookie get/set/delete and browsing-data clearing to
 *               the generation-bound native WKWebView data store.
 */

static char MosaicHostedCookieWebViewIDKey;
static char MosaicHostedCookieCallbacksKey;
static char MosaicHostedDataStoreWebViewIDKey;
static char MosaicHostedDataStoreCallbacksKey;

static NSString* MosaicHostedStringOrEmpty(id value) {
    return [value isKindOfClass:NSString.class] ? value : @"";
}

static NSDictionary* MosaicHostedCookiePayload(NSHTTPCookie* cookie) {
    if (cookie == nil) return @{};
    NSMutableDictionary* payload = [@{
        @"name": cookie.name ?: @"",
        @"value": cookie.value ?: @"",
        @"domain": cookie.domain ?: @"",
        @"path": cookie.path ?: @"/",
        @"secure": @([cookie isSecure]),
        @"httpOnly": @([cookie isHTTPOnly]),
    } mutableCopy];
    NSDate* expires = cookie.expiresDate;
    if (expires != nil) payload[@"expires"] = @(expires.timeIntervalSince1970);
    SEL sameSiteSelector = sel_registerName("sameSitePolicy");
    if ([cookie respondsToSelector:sameSiteSelector]) {
        id sameSite = ((id (*)(id, SEL))objc_msgSend)(cookie, sameSiteSelector);
        if ([sameSite isKindOfClass:NSString.class] && [sameSite length] > 0)
            payload[@"sameSite"] = sameSite;
    }
    return payload;
}

static NSHTTPCookie* MosaicHostedCookieFromPayload(NSDictionary* payload) {
    if (![payload isKindOfClass:NSDictionary.class]) return nil;
    NSString* name = MosaicHostedStringOrEmpty(payload[@"name"]);
    NSString* value = MosaicHostedStringOrEmpty(payload[@"value"]);
    NSString* domain = MosaicHostedStringOrEmpty(payload[@"domain"]);
    NSString* path = MosaicHostedStringOrEmpty(payload[@"path"]);
    if (name.length == 0 || domain.length == 0) return nil;
    if (path.length == 0) path = @"/";

    NSMutableDictionary<NSHTTPCookiePropertyKey, id>* properties = [@{
        NSHTTPCookieName: name,
        NSHTTPCookieValue: value,
        NSHTTPCookieDomain: domain,
        NSHTTPCookiePath: path,
    } mutableCopy];
    if ([payload[@"secure"] boolValue]) properties[NSHTTPCookieSecure] = @"TRUE";
    if ([payload[@"httpOnly"] boolValue]) properties[(NSHTTPCookiePropertyKey)@"HttpOnly"] = @"TRUE";
    if ([payload[@"expires"] respondsToSelector:@selector(doubleValue)]) {
        properties[NSHTTPCookieExpires] = [NSDate dateWithTimeIntervalSince1970:
            [payload[@"expires"] doubleValue]];
    }
    NSString* sameSite = MosaicHostedStringOrEmpty(payload[@"sameSite"]);
    if (sameSite.length > 0)
        properties[(NSHTTPCookiePropertyKey)@"SameSite"] = sameSite;
    return [NSHTTPCookie cookieWithProperties:properties];
}

static NSDictionary* MosaicHostedReadJSONSidecar(NSString* relative) {
    NSString* inputKey = MosaicHostedSafeToken(MosaicHostedWebViewInputKey());
    if (inputKey.length == 0 || relative.length == 0) return nil;
    NSString* prefix = [NSString stringWithFormat:@"MosaicRunner/webview-sidecars/%@/", inputKey];
    if (![relative hasPrefix:prefix]) return nil;
    NSString* leaf = [relative substringFromIndex:prefix.length];
    if (leaf.length == 0 || [leaf containsString:@"/"] || [leaf containsString:@".."] ||
        ![leaf.pathExtension isEqualToString:@"json"]) return nil;
    NSURL* root = MosaicRunnerContainerURL();
    if (root == nil) return nil;
    NSURL* directory = [[[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-sidecars" isDirectory:YES]
        URLByAppendingPathComponent:inputKey isDirectory:YES];
    NSURL* fileURL = [directory URLByAppendingPathComponent:leaf isDirectory:NO];
    NSData* data = [NSData dataWithContentsOfURL:fileURL options:NSDataReadingMappedIfSafe error:nil];
    if (data == nil) return nil;
    id object = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
    [NSFileManager.defaultManager removeItemAtURL:fileURL error:nil];
    return [object isKindOfClass:NSDictionary.class] ? object : nil;
}

@interface WKHTTPCookieStore (MosaicHostedNativeStore)
- (void)mosaic_attachWebViewID:(NSString*)webViewID;
- (void)mosaic_getAllCookies:(void (^)(NSArray<NSHTTPCookie*>*))completionHandler;
- (void)mosaic_setCookie:(NSHTTPCookie*)cookie completionHandler:(void (^)(void))completionHandler;
- (void)mosaic_deleteCookie:(NSHTTPCookie*)cookie completionHandler:(void (^)(void))completionHandler;
- (void)mosaic_handleCookiePayload:(NSDictionary*)payload;
@end

@implementation WKHTTPCookieStore (MosaicHostedNativeStore)
- (NSMutableDictionary<NSString*, NSDictionary*>*)mosaic_cookieCallbacks {
    NSMutableDictionary* callbacks = objc_getAssociatedObject(self, &MosaicHostedCookieCallbacksKey);
    if (callbacks == nil) {
        callbacks = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(self, &MosaicHostedCookieCallbacksKey, callbacks,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return callbacks;
}

- (void)mosaic_attachWebViewID:(NSString*)webViewID {
    if (webViewID.length == 0) return;
    objc_setAssociatedObject(self, &MosaicHostedCookieWebViewIDKey, [webViewID copy],
                             OBJC_ASSOCIATION_COPY_NONATOMIC);
}

- (NSString*)mosaic_cookieWebViewID {
    return objc_getAssociatedObject(self, &MosaicHostedCookieWebViewIDKey);
}

- (void)mosaic_getAllCookies:(void (^)(NSArray<NSHTTPCookie*>*))completionHandler {
    NSString* webViewID = [self mosaic_cookieWebViewID];
    if (webViewID.length == 0) {
        [self mosaic_getAllCookies:completionHandler];
        return;
    }
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil) {
        [self mosaic_cookieCallbacks][requestID] = @{
            @"kind": @"get",
            @"block": [completionHandler copy],
        };
    }
    MosaicHostedWebViewPublish(@{
        @"op": @"cookieGetAll",
        @"id": webViewID,
        @"request": requestID,
    });
}

- (void)mosaic_setCookie:(NSHTTPCookie*)cookie completionHandler:(void (^)(void))completionHandler {
    NSString* webViewID = [self mosaic_cookieWebViewID];
    if (webViewID.length == 0 || cookie == nil) {
        [self mosaic_setCookie:cookie completionHandler:completionHandler];
        return;
    }
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil) {
        [self mosaic_cookieCallbacks][requestID] = @{
            @"kind": @"ack",
            @"block": [completionHandler copy],
        };
    }
    MosaicHostedWebViewPublish(@{
        @"op": @"cookieSet",
        @"id": webViewID,
        @"request": requestID,
        @"cookie": MosaicHostedCookiePayload(cookie),
    });
}

- (void)mosaic_deleteCookie:(NSHTTPCookie*)cookie completionHandler:(void (^)(void))completionHandler {
    NSString* webViewID = [self mosaic_cookieWebViewID];
    if (webViewID.length == 0 || cookie == nil) {
        [self mosaic_deleteCookie:cookie completionHandler:completionHandler];
        return;
    }
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil) {
        [self mosaic_cookieCallbacks][requestID] = @{
            @"kind": @"ack",
            @"block": [completionHandler copy],
        };
    }
    MosaicHostedWebViewPublish(@{
        @"op": @"cookieDelete",
        @"id": webViewID,
        @"request": requestID,
        @"cookie": MosaicHostedCookiePayload(cookie),
    });
}

- (void)mosaic_handleCookiePayload:(NSDictionary*)payload {
    NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class]
        ? payload[@"request"] : nil;
    NSDictionary* callback = requestID.length > 0 ? [self mosaic_cookieCallbacks][requestID] : nil;
    if (callback == nil) return;
    [[self mosaic_cookieCallbacks] removeObjectForKey:requestID];

    if ([callback[@"kind"] isEqualToString:@"get"]) {
        NSDictionary* sidecar = nil;
        NSString* relative = [payload[@"sidecar"] isKindOfClass:NSString.class]
            ? payload[@"sidecar"] : nil;
        if (relative.length > 0) sidecar = MosaicHostedReadJSONSidecar(relative);
        NSArray* records = [sidecar[@"cookies"] isKindOfClass:NSArray.class]
            ? sidecar[@"cookies"] : ([payload[@"cookies"] isKindOfClass:NSArray.class]
                ? payload[@"cookies"] : @[]);
        NSMutableArray<NSHTTPCookie*>* cookies = [NSMutableArray arrayWithCapacity:records.count];
        for (id record in records) {
            NSHTTPCookie* cookie = MosaicHostedCookieFromPayload(record);
            if (cookie != nil) [cookies addObject:cookie];
        }
        void (^block)(NSArray<NSHTTPCookie*>*) = callback[@"block"];
        if (block != nil) block(cookies);
    } else {
        void (^block)(void) = callback[@"block"];
        if (block != nil) block();
    }
}
@end

@interface WKWebsiteDataStore (MosaicHostedNativeStore)
- (void)mosaic_attachWebViewID:(NSString*)webViewID;
- (void)mosaic_removeDataOfTypes:(NSSet<NSString*>*)dataTypes
                   modifiedSince:(NSDate*)date
               completionHandler:(void (^)(void))completionHandler;
- (void)mosaic_handleDataStorePayload:(NSDictionary*)payload;
@end

@implementation WKWebsiteDataStore (MosaicHostedNativeStore)
- (NSMutableDictionary<NSString*, id>*)mosaic_dataStoreCallbacks {
    NSMutableDictionary* callbacks = objc_getAssociatedObject(self, &MosaicHostedDataStoreCallbacksKey);
    if (callbacks == nil) {
        callbacks = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(self, &MosaicHostedDataStoreCallbacksKey, callbacks,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return callbacks;
}

- (void)mosaic_attachWebViewID:(NSString*)webViewID {
    if (webViewID.length == 0) return;
    objc_setAssociatedObject(self, &MosaicHostedDataStoreWebViewIDKey, [webViewID copy],
                             OBJC_ASSOCIATION_COPY_NONATOMIC);
    [self.httpCookieStore mosaic_attachWebViewID:webViewID];
}

- (NSString*)mosaic_dataStoreWebViewID {
    return objc_getAssociatedObject(self, &MosaicHostedDataStoreWebViewIDKey);
}

- (void)mosaic_removeDataOfTypes:(NSSet<NSString*>*)dataTypes
                   modifiedSince:(NSDate*)date
               completionHandler:(void (^)(void))completionHandler {
    NSString* webViewID = [self mosaic_dataStoreWebViewID];
    if (webViewID.length == 0) {
        [self mosaic_removeDataOfTypes:dataTypes modifiedSince:date completionHandler:completionHandler];
        return;
    }
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil)
        [self mosaic_dataStoreCallbacks][requestID] = [completionHandler copy];
    MosaicHostedWebViewPublish(@{
        @"op": @"dataStoreClear",
        @"id": webViewID,
        @"request": requestID,
        @"types": dataTypes.allObjects ?: @[],
        @"modifiedSince": @(date != nil ? date.timeIntervalSince1970 : 0.0),
    });
}

- (void)mosaic_handleDataStorePayload:(NSDictionary*)payload {
    NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class]
        ? payload[@"request"] : nil;
    void (^block)(void) = requestID.length > 0 ? [self mosaic_dataStoreCallbacks][requestID] : nil;
    if (requestID.length > 0) [[self mosaic_dataStoreCallbacks] removeObjectForKey:requestID];
    if (block != nil) block();
}
@end

@interface WKWebView (MosaicHostedNativeStoreAttach)
- (instancetype)mosaic_cookieInitWithFrame:(CGRect)frame configuration:(WKWebViewConfiguration*)configuration;
@end

@implementation WKWebView (MosaicHostedNativeStoreAttach)
- (instancetype)mosaic_cookieInitWithFrame:(CGRect)frame configuration:(WKWebViewConfiguration*)configuration {
    WKWebView* webView = [self mosaic_cookieInitWithFrame:frame configuration:configuration];
    if (webView.mosaicWebViewID.length > 0) {
        [webView.configuration.websiteDataStore mosaic_attachWebViewID:webView.mosaicWebViewID];
    }
    return webView;
}
@end

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (![payload isKindOfClass:NSDictionary.class]) return NO;
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    if ([kind isEqualToString:@"webViewCookieResult"] ||
        [kind isEqualToString:@"webViewCookieAck"] ||
        [kind isEqualToString:@"webViewDataStoreAck"]) {
        NSString* expectedKey = MosaicHostedWebViewInputKey();
        NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
            ? payload[@"inputKey"] : expectedKey;
        if (suppliedKey.length > 0 && ![suppliedKey isEqualToString:expectedKey]) return YES;
        WKWebView* webView = MosaicHostedWeakWebViewLookup(payload);
        if (webView == nil) return YES;
        if ([kind isEqualToString:@"webViewDataStoreAck"])
            [webView.configuration.websiteDataStore mosaic_handleDataStorePayload:payload];
        else
            [webView.configuration.websiteDataStore.httpCookieStore mosaic_handleCookiePayload:payload];
        return YES;
    }
    return MosaicHostedWebViewHandleControlPayloadEdgeCases(payload);
}

__attribute__((constructor))
static void MosaicHostedInstallNativeStoreContracts(void) {
    Class cookieClass = NSClassFromString(@"WKHTTPCookieStore");
    if (cookieClass != Nil) {
        MosaicHostedInstallExchange(cookieClass,
            sel_registerName("getAllCookies:"), @selector(mosaic_getAllCookies:));
        MosaicHostedInstallExchange(cookieClass,
            sel_registerName("setCookie:completionHandler:"),
            @selector(mosaic_setCookie:completionHandler:));
        MosaicHostedInstallExchange(cookieClass,
            sel_registerName("deleteCookie:completionHandler:"),
            @selector(mosaic_deleteCookie:completionHandler:));
    }
    Class dataStoreClass = NSClassFromString(@"WKWebsiteDataStore");
    if (dataStoreClass != Nil) {
        MosaicHostedInstallExchange(dataStoreClass,
            sel_registerName("removeDataOfTypes:modifiedSince:completionHandler:"),
            @selector(mosaic_removeDataOfTypes:modifiedSince:completionHandler:));
    }
    Class webViewClass = NSClassFromString(@"WKWebView");
    if (webViewClass != Nil) {
        MosaicHostedInstallExchange(webViewClass,
            sel_registerName("initWithFrame:configuration:"),
            @selector(mosaic_cookieInitWithFrame:configuration:));
    }
}
