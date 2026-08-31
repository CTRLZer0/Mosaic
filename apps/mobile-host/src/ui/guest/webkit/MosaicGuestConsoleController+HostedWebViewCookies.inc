/*
 * Mosaic — hosted native WebKit data-store provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: executes guest WKHTTPCookieStore/WKWebsiteDataStore requests against
 *         the exact native data store owned by the host WKWebView.
 * Changelog:
 * - 2026-08-31: fail closed when a runner input key has no slot app-group mapping.
 * - 2026-08-31: make native WebKit authoritative for cookies and browsing-data
 *               clearing; large cookie snapshots use generation-scoped sidecars.
 */

static NSDictionary* MosaicHostedNativeCookiePayload(NSHTTPCookie* cookie) {
    if (cookie == nil) return @{};
    NSMutableDictionary* payload = [@{
        @"name": cookie.name ?: @"",
        @"value": cookie.value ?: @"",
        @"domain": cookie.domain ?: @"",
        @"path": cookie.path ?: @"/",
        @"secure": @([cookie isSecure]),
        @"httpOnly": @([cookie isHTTPOnly]),
    } mutableCopy];
    if (cookie.expiresDate != nil)
        payload[@"expires"] = @(cookie.expiresDate.timeIntervalSince1970);
    SEL sameSiteSelector = sel_registerName("sameSitePolicy");
    if ([cookie respondsToSelector:sameSiteSelector]) {
        id sameSite = ((id (*)(id, SEL))objc_msgSend)(cookie, sameSiteSelector);
        if ([sameSite isKindOfClass:NSString.class] && [sameSite length] > 0)
            payload[@"sameSite"] = sameSite;
    }
    return payload;
}

static NSHTTPCookie* MosaicHostedNativeCookieFromPayload(NSDictionary* payload) {
    if (![payload isKindOfClass:NSDictionary.class]) return nil;
    NSString* name = [payload[@"name"] isKindOfClass:NSString.class] ? payload[@"name"] : @"";
    NSString* value = [payload[@"value"] isKindOfClass:NSString.class] ? payload[@"value"] : @"";
    NSString* domain = [payload[@"domain"] isKindOfClass:NSString.class] ? payload[@"domain"] : @"";
    NSString* path = [payload[@"path"] isKindOfClass:NSString.class] ? payload[@"path"] : @"/";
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
    if ([payload[@"expires"] respondsToSelector:@selector(doubleValue)])
        properties[NSHTTPCookieExpires] = [NSDate dateWithTimeIntervalSince1970:[payload[@"expires"] doubleValue]];
    NSString* sameSite = [payload[@"sameSite"] isKindOfClass:NSString.class] ? payload[@"sameSite"] : nil;
    if (sameSite.length > 0) properties[(NSHTTPCookiePropertyKey)@"SameSite"] = sameSite;
    return [NSHTTPCookie cookieWithProperties:properties];
}

static NSString* MosaicHostedWriteJSONSidecar(MOSAICHostedWebViewState* state, id object) {
    if (state.inputKey.length == 0 || object == nil ||
        ![NSJSONSerialization isValidJSONObject:object]) return nil;
    NSData* data = [NSJSONSerialization dataWithJSONObject:object options:0 error:nil];
    if (data == nil) return nil;
    NSString* group = MOSAICRunnerAppGroupForInputKey(state.inputKey);
    if (group.length == 0) return nil;
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:group];
    if (groupURL == nil) return nil;
    NSURL* directory = [[[groupURL URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-sidecars" isDirectory:YES]
        URLByAppendingPathComponent:state.inputKey isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES
                                                 attributes:@{NSFilePosixPermissions: @0700}
                                                      error:nil]) return nil;
    NSString* leaf = [[NSString stringWithFormat:@"host-%@", NSUUID.UUID.UUIDString]
        stringByAppendingPathExtension:@"json"];
    NSURL* fileURL = [directory URLByAppendingPathComponent:leaf isDirectory:NO];
    if (![data writeToURL:fileURL options:NSDataWritingAtomic error:nil]) return nil;
    return [NSString stringWithFormat:@"MosaicRunner/webview-sidecars/%@/%@",
            state.inputKey, leaf];
}

static id MosaicHostedNativeDataStore(MOSAICHostedWebViewState* state) {
    return MosaicHostedSend0(state.configuration, "websiteDataStore");
}

static id MosaicHostedNativeCookieStore(MOSAICHostedWebViewState* state) {
    return MosaicHostedSend0(MosaicHostedNativeDataStore(state), "httpCookieStore");
}

static void MosaicHostedSendCookieAck(MOSAICHostedWebViewState* state,
                                      NSString* requestID,
                                      NSString* errorText) {
    NSMutableDictionary* event = [@{
        @"kind": @"webViewCookieAck",
        @"request": requestID ?: @"",
    } mutableCopy];
    if (errorText.length > 0) event[@"error"] = errorText;
    MosaicHostedSendGuestEvent(state, event);
}

@interface MOSAICHostedWebViewManager (MosaicHostedNativeDataStore)
- (void)mosaic_cookieHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedNativeDataStore)
- (void)mosaic_cookieHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    BOOL nativeDataOperation = [op isEqualToString:@"cookieGetAll"] ||
        [op isEqualToString:@"cookieSet"] || [op isEqualToString:@"cookieDelete"] ||
        [op isEqualToString:@"dataStoreClear"];
    if (!nativeDataOperation) {
        [self mosaic_cookieHandleRecord:record];
        return;
    }

    if (![record isKindOfClass:NSDictionary.class] || [record[@"version"] integerValue] != 1) return;
    MOSAICHostedWebViewState* state = [self stateForRecord:record];
    NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class] ? record[@"inputKey"] : nil;
    NSString* requestID = [record[@"request"] isKindOfClass:NSString.class] ? record[@"request"] : nil;
    if (state == nil || inputKey.length == 0 || ![inputKey isEqualToString:state.inputKey] ||
        requestID.length == 0) return;

    if ([op isEqualToString:@"cookieGetAll"]) {
        id cookieStore = MosaicHostedNativeCookieStore(state);
        SEL selector = sel_registerName("getAllCookies:");
        if (cookieStore == nil || ![cookieStore respondsToSelector:selector]) {
            MosaicHostedSendGuestEvent(state, [@{
                @"kind": @"webViewCookieResult", @"request": requestID, @"cookies": @[],
                @"error": @"native WKHTTPCookieStore unavailable",
            } mutableCopy]);
            return;
        }
        __weak MOSAICHostedWebViewState* weakState = state;
        void (^completion)(NSArray*) = ^(NSArray* cookies) {
            MOSAICHostedWebViewState* strongState = weakState;
            if (strongState == nil) return;
            NSMutableArray* records = [NSMutableArray arrayWithCapacity:cookies.count];
            for (id candidate in cookies) {
                if ([candidate isKindOfClass:NSHTTPCookie.class])
                    [records addObject:MosaicHostedNativeCookiePayload(candidate)];
            }
            NSDictionary* snapshot = @{ @"cookies": records };
            NSString* sidecar = MosaicHostedWriteJSONSidecar(strongState, snapshot);
            NSMutableDictionary* event = [@{
                @"kind": @"webViewCookieResult",
                @"request": requestID,
            } mutableCopy];
            if (sidecar.length > 0) event[@"sidecar"] = sidecar;
            else if ([NSJSONSerialization dataWithJSONObject:snapshot options:0 error:nil].length < 8 * 1024)
                event[@"cookies"] = records;
            else event[@"error"] = @"unable to stage native cookie snapshot";
            MosaicHostedSendGuestEvent(strongState, event);
        };
        ((void (*)(id, SEL, id))objc_msgSend)(cookieStore, selector, [completion copy]);
        return;
    }

    if ([op isEqualToString:@"cookieSet"] || [op isEqualToString:@"cookieDelete"]) {
        id cookieStore = MosaicHostedNativeCookieStore(state);
        NSHTTPCookie* cookie = MosaicHostedNativeCookieFromPayload(record[@"cookie"]);
        SEL selector = [op isEqualToString:@"cookieSet"]
            ? sel_registerName("setCookie:completionHandler:")
            : sel_registerName("deleteCookie:completionHandler:");
        if (cookieStore == nil || cookie == nil || ![cookieStore respondsToSelector:selector]) {
            MosaicHostedSendCookieAck(state, requestID, @"native cookie mutation unavailable");
            return;
        }
        __weak MOSAICHostedWebViewState* weakState = state;
        void (^completion)(void) = ^{
            MOSAICHostedWebViewState* strongState = weakState;
            if (strongState != nil) MosaicHostedSendCookieAck(strongState, requestID, nil);
        };
        ((void (*)(id, SEL, id, id))objc_msgSend)(cookieStore, selector, cookie, [completion copy]);
        return;
    }

    id dataStore = MosaicHostedNativeDataStore(state);
    SEL selector = sel_registerName("removeDataOfTypes:modifiedSince:completionHandler:");
    if (dataStore == nil || ![dataStore respondsToSelector:selector]) {
        MosaicHostedSendGuestEvent(state, [@{
            @"kind": @"webViewDataStoreAck", @"request": requestID,
            @"error": @"native WKWebsiteDataStore unavailable",
        } mutableCopy]);
        return;
    }
    NSArray* requested = [record[@"types"] isKindOfClass:NSArray.class] ? record[@"types"] : @[];
    NSSet* types = requested.count > 0 ? [NSSet setWithArray:requested] : nil;
    if (types.count == 0) {
        Class dataStoreClass = NSClassFromString(@"WKWebsiteDataStore");
        SEL allSelector = sel_registerName("allWebsiteDataTypes");
        if ([dataStoreClass respondsToSelector:allSelector])
            types = ((id (*)(id, SEL))objc_msgSend)(dataStoreClass, allSelector);
    }
    if (types == nil) types = [NSSet set];
    NSDate* date = [NSDate dateWithTimeIntervalSince1970:[record[@"modifiedSince"] doubleValue]];
    __weak MOSAICHostedWebViewState* weakState = state;
    void (^completion)(void) = ^{
        MOSAICHostedWebViewState* strongState = weakState;
        if (strongState != nil) {
            MosaicHostedSendGuestEvent(strongState,
                [@{ @"kind": @"webViewDataStoreAck", @"request": requestID } mutableCopy]);
        }
    };
    ((void (*)(id, SEL, id, id, id))objc_msgSend)(dataStore, selector, types, date, [completion copy]);
}
@end

__attribute__((constructor))
static void MosaicHostedInstallNativeDataStoreProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass, @selector(mosaic_cookieHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
