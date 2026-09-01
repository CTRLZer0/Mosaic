/*
 * Mosaic — hosted native WebKit authentication provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: forwards serializable HTTP authentication challenges to the guest
 *         navigation delegate. Server-trust and client-certificate objects stay
 *         native and use WebKit/Foundation default handling.
 * Changelog:
 * - 2026-08-31: initial challenge/decision bridge.
 */

static char MosaicHostedAuthenticationDecisionsKey;
static const NSTimeInterval MosaicHostedAuthenticationTimeout = 15.0;

static NSMutableDictionary* MosaicHostedAuthenticationDecisions(MOSAICHostedWebViewState* state) {
    NSMutableDictionary* pending = objc_getAssociatedObject(state, &MosaicHostedAuthenticationDecisionsKey);
    if (pending == nil) {
        pending = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(state, &MosaicHostedAuthenticationDecisionsKey, pending,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return pending;
}

static NSDictionary* MosaicHostedAuthenticationCredentialPayload(NSURLCredential* credential) {
    if (credential == nil) return @{};
    NSMutableDictionary* payload = [NSMutableDictionary dictionary];
    if (credential.user.length > 0) payload[@"user"] = credential.user;
    if (credential.password != nil) payload[@"password"] = credential.password;
    payload[@"persistence"] = @(credential.persistence);
    return payload;
}

static NSDictionary* MosaicHostedAuthenticationResponsePayload(NSURLResponse* response) {
    if (response == nil) return @{};
    NSMutableDictionary* payload = [@{
        @"url": response.URL.absoluteString ?: @"",
        @"mime": response.MIMEType ?: @"",
    } mutableCopy];
    if ([response isKindOfClass:NSHTTPURLResponse.class]) {
        NSHTTPURLResponse* http = (NSHTTPURLResponse*)response;
        payload[@"status"] = @(http.statusCode);
        if (http.allHeaderFields.count > 0) payload[@"headers"] = http.allHeaderFields;
    }
    return payload;
}

static BOOL MosaicHostedAuthenticationIsOpaqueSecurityChallenge(NSURLProtectionSpace* space) {
    NSString* method = space.authenticationMethod;
    return [method isEqualToString:NSURLAuthenticationMethodServerTrust] ||
           [method isEqualToString:NSURLAuthenticationMethodClientCertificate];
}

@implementation MOSAICHostedNavigationDelegate (MosaicHostedAuthentication)
- (void)webView:(id)webView
        didReceiveAuthenticationChallenge:(NSURLAuthenticationChallenge*)challenge
        completionHandler:(void (^)(NSInteger, NSURLCredential*))completionHandler {
    (void)webView;
    MOSAICHostedWebViewState* state = self.state;
    if (state == nil || completionHandler == nil) return;
    NSURLProtectionSpace* space = challenge.protectionSpace;
    if (space == nil || MosaicHostedAuthenticationIsOpaqueSecurityChallenge(space)) {
        completionHandler(1, nil); // perform default handling for opaque security material
        return;
    }

    NSString* requestID = NSUUID.UUID.UUIDString;
    MosaicHostedAuthenticationDecisions(state)[requestID] = [completionHandler copy];
    NSMutableDictionary* event = [@{
        @"kind": @"webViewAuthenticationChallenge",
        @"request": requestID,
        @"protectionSpace": @{
            @"host": space.host ?: @"",
            @"port": @(space.port),
            @"protocol": space.protocol ?: @"",
            @"realm": space.realm ?: @"",
            @"authenticationMethod": space.authenticationMethod ?: NSURLAuthenticationMethodDefault,
        },
        @"previousFailureCount": @(challenge.previousFailureCount),
        @"proposedCredential": MosaicHostedAuthenticationCredentialPayload(challenge.proposedCredential),
    } mutableCopy];
    NSDictionary* failure = MosaicHostedAuthenticationResponsePayload(challenge.failureResponse);
    if (failure.count > 0) event[@"failureResponse"] = failure;
    if (challenge.error.localizedDescription.length > 0)
        event[@"error"] = challenge.error.localizedDescription;

    if (!MosaicHostedSendGuestEvent(state, event)) {
        [MosaicHostedAuthenticationDecisions(state) removeObjectForKey:requestID];
        completionHandler(1, nil);
        return;
    }
    __weak MOSAICHostedWebViewState* weakState = state;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                 (int64_t)(MosaicHostedAuthenticationTimeout * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        MOSAICHostedWebViewState* strongState = weakState;
        void (^pending)(NSInteger, NSURLCredential*) = requestID.length > 0
            ? MosaicHostedAuthenticationDecisions(strongState)[requestID] : nil;
        if (pending == nil) return;
        [MosaicHostedAuthenticationDecisions(strongState) removeObjectForKey:requestID];
        pending(1, nil);
    });
}
@end

@interface MOSAICHostedWebViewManager (MosaicHostedAuthenticationProvider)
- (void)mosaic_authenticationHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedAuthenticationProvider)
- (void)mosaic_authenticationHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    if (![op isEqualToString:@"authenticationDecision"]) {
        [self mosaic_authenticationHandleRecord:record];
        return;
    }
    MOSAICHostedWebViewState* state = [self stateForRecord:record];
    NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class] ? record[@"inputKey"] : nil;
    NSString* requestID = [record[@"request"] isKindOfClass:NSString.class] ? record[@"request"] : nil;
    if (state == nil || inputKey.length == 0 || ![inputKey isEqualToString:state.inputKey] ||
        requestID.length == 0) return;
    void (^completion)(NSInteger, NSURLCredential*) = MosaicHostedAuthenticationDecisions(state)[requestID];
    if (completion == nil) return;
    [MosaicHostedAuthenticationDecisions(state) removeObjectForKey:requestID];

    NSURLCredential* credential = nil;
    NSDictionary* payload = [record[@"credential"] isKindOfClass:NSDictionary.class]
        ? record[@"credential"] : @{};
    NSString* user = [payload[@"user"] isKindOfClass:NSString.class] ? payload[@"user"] : nil;
    NSString* password = [payload[@"password"] isKindOfClass:NSString.class]
        ? payload[@"password"] : nil;
    if (user != nil || password != nil) {
        credential = [NSURLCredential credentialWithUser:user ?: @""
                                                password:password ?: @""
                                             persistence:(NSURLCredentialPersistence)
                                                [payload[@"persistence"] integerValue]];
    }
    completion([record[@"disposition"] integerValue], credential);
}
@end

static void MosaicHostedInstallAuthenticationProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass,
        @selector(mosaic_authenticationHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
