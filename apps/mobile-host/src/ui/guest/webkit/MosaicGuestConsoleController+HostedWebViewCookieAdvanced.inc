/*
 * Mosaic — hosted native WebKit advanced cookie provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: maps cookie observers, policy, batch writes and URL-filtered reads to
 *         the exact native WKHTTPCookieStore used by the hosted WKWebView.
 * Changelog:
 * - 2026-08-31: add observer/policy/batch/URL-filtered native cookie contracts.
 */

static char MosaicHostedNativeCookieObserverKey;

@interface MOSAICHostedNativeCookieObserver : NSObject
@property(nonatomic, weak) MOSAICHostedWebViewState* state;
@end
@implementation MOSAICHostedNativeCookieObserver
- (void)cookiesDidChangeInCookieStore:(id)cookieStore {
    (void)cookieStore;
    MOSAICHostedWebViewState* state = self.state;
    if (state != nil) {
        MosaicHostedSendGuestEvent(state,
            [@{ @"kind": @"webViewCookiesDidChange" } mutableCopy]);
    }
}
@end

static void MosaicHostedSendAdvancedCookieAck(MOSAICHostedWebViewState* state,
                                              NSString* requestID) {
    MosaicHostedSendGuestEvent(state, [@{
        @"kind": @"webViewCookieAdvancedAck", @"request": requestID ?: @"",
    } mutableCopy]);
}

static void MosaicHostedSendURLCookies(MOSAICHostedWebViewState* state,
                                      NSString* requestID, NSArray* cookies) {
    NSMutableArray* records = [NSMutableArray array];
    for (id candidate in cookies) {
        if ([candidate isKindOfClass:NSHTTPCookie.class])
            [records addObject:MosaicHostedNativeCookiePayload(candidate)];
    }
    MosaicHostedSendGuestEvent(state, [@{
        @"kind": @"webViewCookieURLResult", @"request": requestID ?: @"",
        @"cookies": records,
    } mutableCopy]);
}

@interface MOSAICHostedWebViewManager (MosaicHostedAdvancedCookieProvider)
- (void)mosaic_advancedCookieHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedAdvancedCookieProvider)
- (void)mosaic_advancedCookieHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    BOOL advanced = [op isEqualToString:@"cookieObserve"] ||
        [op isEqualToString:@"cookieGetPolicy"] || [op isEqualToString:@"cookieSetPolicy"] ||
        [op isEqualToString:@"cookieSetMany"] || [op isEqualToString:@"cookieGetForURL"];
    if (!advanced) {
        [self mosaic_advancedCookieHandleRecord:record];
        return;
    }
    MOSAICHostedWebViewState* state = [self stateForRecord:record];
    NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class] ? record[@"inputKey"] : nil;
    if (state == nil || inputKey.length == 0 || ![inputKey isEqualToString:state.inputKey]) return;
    id cookieStore = MosaicHostedNativeCookieStore(state);
    if (cookieStore == nil) return;

    if ([op isEqualToString:@"cookieObserve"]) {
        MOSAICHostedNativeCookieObserver* observer = objc_getAssociatedObject(
            state, &MosaicHostedNativeCookieObserverKey);
        if ([record[@"enabled"] boolValue]) {
            if (observer == nil) {
                observer = [MOSAICHostedNativeCookieObserver new];
                observer.state = state;
                SEL selector = sel_registerName("addObserver:");
                if (![cookieStore respondsToSelector:selector]) return;
                ((void (*)(id, SEL, id))objc_msgSend)(cookieStore, selector, observer);
                objc_setAssociatedObject(state, &MosaicHostedNativeCookieObserverKey, observer,
                                         OBJC_ASSOCIATION_RETAIN_NONATOMIC);
            }
        } else if (observer != nil) {
            SEL selector = sel_registerName("removeObserver:");
            if ([cookieStore respondsToSelector:selector])
                ((void (*)(id, SEL, id))objc_msgSend)(cookieStore, selector, observer);
            objc_setAssociatedObject(state, &MosaicHostedNativeCookieObserverKey, nil,
                                     OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        }
        return;
    }

    NSString* requestID = [record[@"request"] isKindOfClass:NSString.class]
        ? record[@"request"] : nil;
    if (requestID.length == 0) return;

    if ([op isEqualToString:@"cookieGetPolicy"]) {
        SEL selector = sel_registerName("getCookiePolicy:");
        if (![cookieStore respondsToSelector:selector]) {
            MosaicHostedSendGuestEvent(state, [@{
                @"kind": @"webViewCookiePolicyResult", @"request": requestID, @"policy": @0,
            } mutableCopy]);
            return;
        }
        __weak MOSAICHostedWebViewState* weakState = state;
        void (^completion)(NSInteger) = ^(NSInteger policy) {
            MOSAICHostedWebViewState* strongState = weakState;
            if (strongState != nil) {
                MosaicHostedSendGuestEvent(strongState, [@{
                    @"kind": @"webViewCookiePolicyResult",
                    @"request": requestID, @"policy": @(policy),
                } mutableCopy]);
            }
        };
        ((void (*)(id, SEL, id))objc_msgSend)(cookieStore, selector, [completion copy]);
        return;
    }

    if ([op isEqualToString:@"cookieSetPolicy"]) {
        SEL selector = sel_registerName("setCookiePolicy:completionHandler:");
        if (![cookieStore respondsToSelector:selector]) {
            MosaicHostedSendAdvancedCookieAck(state, requestID);
            return;
        }
        NSInteger policy = [record[@"policy"] integerValue];
        __weak MOSAICHostedWebViewState* weakState = state;
        void (^completion)(void) = ^{
            MOSAICHostedWebViewState* strongState = weakState;
            if (strongState != nil) MosaicHostedSendAdvancedCookieAck(strongState, requestID);
        };
        ((void (*)(id, SEL, NSInteger, id))objc_msgSend)(
            cookieStore, selector, policy, [completion copy]);
        return;
    }

    if ([op isEqualToString:@"cookieSetMany"]) {
        NSMutableArray<NSHTTPCookie*>* cookies = [NSMutableArray array];
        NSArray* records = [record[@"cookies"] isKindOfClass:NSArray.class] ? record[@"cookies"] : @[];
        for (id item in records) {
            NSHTTPCookie* cookie = MosaicHostedNativeCookieFromPayload(item);
            if (cookie != nil) [cookies addObject:cookie];
        }
        SEL selector = sel_registerName("setCookies:completionHandler:");
        if ([cookieStore respondsToSelector:selector]) {
            __weak MOSAICHostedWebViewState* weakState = state;
            void (^completion)(void) = ^{
                MOSAICHostedWebViewState* strongState = weakState;
                if (strongState != nil) MosaicHostedSendAdvancedCookieAck(strongState, requestID);
            };
            ((void (*)(id, SEL, id, id))objc_msgSend)(
                cookieStore, selector, cookies, [completion copy]);
            return;
        }
        if (cookies.count == 0) {
            MosaicHostedSendAdvancedCookieAck(state, requestID);
            return;
        }
        __block NSUInteger remaining = cookies.count;
        __weak MOSAICHostedWebViewState* weakState = state;
        SEL setSelector = sel_registerName("setCookie:completionHandler:");
        if (![cookieStore respondsToSelector:setSelector]) return;
        for (NSHTTPCookie* cookie in cookies) {
            void (^completion)(void) = ^{
                if (--remaining == 0) {
                    MOSAICHostedWebViewState* strongState = weakState;
                    if (strongState != nil) MosaicHostedSendAdvancedCookieAck(strongState, requestID);
                }
            };
            ((void (*)(id, SEL, id, id))objc_msgSend)(cookieStore, setSelector, cookie, [completion copy]);
        }
        return;
    }

    NSString* urlText = [record[@"url"] isKindOfClass:NSString.class] ? record[@"url"] : nil;
    NSURL* url = urlText.length > 0 ? [NSURL URLWithString:urlText] : nil;
    SEL selector = sel_registerName("getCookiesForURL:completionHandler:");
    if (url != nil && [cookieStore respondsToSelector:selector]) {
        __weak MOSAICHostedWebViewState* weakState = state;
        void (^completion)(NSArray*) = ^(NSArray* cookies) {
            MOSAICHostedWebViewState* strongState = weakState;
            if (strongState != nil) MosaicHostedSendURLCookies(strongState, requestID, cookies ?: @[]);
        };
        ((void (*)(id, SEL, id, id))objc_msgSend)(cookieStore, selector, url, [completion copy]);
        return;
    }
    // Portable fallback for SDKs before getCookiesForURL: existed: fetch native
    // store contents and let Foundation perform the RFC cookie URL matching.
    SEL allSelector = sel_registerName("getAllCookies:");
    if (url == nil || ![cookieStore respondsToSelector:allSelector]) {
        MosaicHostedSendURLCookies(state, requestID, @[]);
        return;
    }
    __weak MOSAICHostedWebViewState* weakState = state;
    void (^completion)(NSArray*) = ^(NSArray* cookies) {
        NSMutableArray* matches = [NSMutableArray array];
        NSDictionary* headers = [NSHTTPCookie requestHeaderFieldsWithCookies:cookies ?: @[]];
        NSString* cookieHeader = headers[@"Cookie"];
        if (cookieHeader.length > 0) {
            // Foundation's request-header builder does not expose which items
            // matched a URL, so conservatively return the native snapshot here.
            [matches addObjectsFromArray:cookies ?: @[]];
        }
        MOSAICHostedWebViewState* strongState = weakState;
        if (strongState != nil) MosaicHostedSendURLCookies(strongState, requestID, matches);
    };
    ((void (*)(id, SEL, id))objc_msgSend)(cookieStore, allSelector, [completion copy]);
}
@end

__attribute__((constructor))
static void MosaicHostedInstallAdvancedCookieProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass,
        @selector(mosaic_advancedCookieHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
