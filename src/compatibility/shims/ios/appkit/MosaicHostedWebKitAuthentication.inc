/*
 * Mosaic — hosted WebKit authentication bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: reconstructs serializable URL authentication challenges for the
 *         desktop navigation delegate. Trust/client-certificate challenges
 *         intentionally remain native because their security objects cannot
 *         be safely reconstructed across the process boundary.
 * Changelog:
 * - 2026-08-31: initial HTTP authentication challenge forwarding.
 */

static NSDictionary* MosaicHostedCredentialRecord(NSURLCredential* credential) {
    if (credential == nil) return @{};
    NSMutableDictionary* record = [NSMutableDictionary dictionary];
    if (credential.user.length > 0) record[@"user"] = credential.user;
    if (credential.password != nil) record[@"password"] = credential.password;
    record[@"persistence"] = @(credential.persistence);
    return record;
}

static BOOL MosaicHostedAuthenticationIsOpaqueSecurityMethod(NSString* method) {
    return [method isEqualToString:NSURLAuthenticationMethodServerTrust] ||
           [method isEqualToString:NSURLAuthenticationMethodClientCertificate];
}

static BOOL MosaicHostedHandleAuthenticationPayload(NSDictionary* payload) {
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    if (![kind isEqualToString:@"webViewAuthenticationChallenge"]) return NO;
    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : nil;
    if (expectedKey.length == 0 || suppliedKey.length == 0 ||
        ![suppliedKey isEqualToString:expectedKey]) return YES;
    WKWebView* webView = MosaicHostedWeakWebViewLookup(payload);
    if (webView == nil) return YES;
    NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class]
        ? payload[@"request"] : nil;
    NSDictionary* protection = [payload[@"protectionSpace"] isKindOfClass:NSDictionary.class]
        ? payload[@"protectionSpace"] : @{};
    NSString* host = [protection[@"host"] isKindOfClass:NSString.class] ? protection[@"host"] : @"";
    NSInteger port = [protection[@"port"] integerValue];
    NSString* protocol = [protection[@"protocol"] isKindOfClass:NSString.class]
        ? protection[@"protocol"] : nil;
    NSString* realm = [protection[@"realm"] isKindOfClass:NSString.class]
        ? protection[@"realm"] : nil;
    NSString* method = [protection[@"authenticationMethod"] isKindOfClass:NSString.class]
        ? protection[@"authenticationMethod"] : NSURLAuthenticationMethodDefault;
    // Trust and client-identity objects must never be reconstructed from a
    // serialized guest payload. The native provider normally consumes these
    // challenges before transport; keep the guest fail-closed as well.
    if (MosaicHostedAuthenticationIsOpaqueSecurityMethod(method)) {
        MosaicHostedWebViewPublish(@{
            @"op": @"authenticationDecision", @"id": webView.mosaicWebViewID ?: @"",
            @"request": requestID ?: @"", @"disposition": @1,
        });
        return YES;
    }
    NSURLProtectionSpace* space = [[NSURLProtectionSpace alloc]
        initWithHost:host port:port protocol:protocol realm:realm authenticationMethod:method];

    NSDictionary* proposedRecord = [payload[@"proposedCredential"] isKindOfClass:NSDictionary.class]
        ? payload[@"proposedCredential"] : @{};
    NSURLCredential* proposed = nil;
    NSString* user = [proposedRecord[@"user"] isKindOfClass:NSString.class]
        ? proposedRecord[@"user"] : nil;
    NSString* password = [proposedRecord[@"password"] isKindOfClass:NSString.class]
        ? proposedRecord[@"password"] : nil;
    if (user != nil || password != nil) {
        proposed = [NSURLCredential credentialWithUser:user ?: @""
                                              password:password ?: @""
                                           persistence:[proposedRecord[@"persistence"] integerValue]];
    }

    NSURLResponse* failureResponse = nil;
    NSDictionary* responseRecord = [payload[@"failureResponse"] isKindOfClass:NSDictionary.class]
        ? payload[@"failureResponse"] : nil;
    if (responseRecord != nil) failureResponse = MosaicHostedNavigationResponseFromPayload(responseRecord);
    NSError* challengeError = nil;
    NSString* errorText = [payload[@"error"] isKindOfClass:NSString.class] ? payload[@"error"] : nil;
    if (errorText.length > 0) {
        challengeError = [NSError errorWithDomain:@"MosaicHostedWebKit" code:41
            userInfo:@{NSLocalizedDescriptionKey: errorText}];
    }
    NSURLAuthenticationChallenge* challenge = [[NSURLAuthenticationChallenge alloc]
        initWithProtectionSpace:space
             proposedCredential:proposed
           previousFailureCount:[payload[@"previousFailureCount"] integerValue]
                failureResponse:failureResponse
                          error:challengeError
                         sender:nil];

    void (^completion)(NSInteger, NSURLCredential*) = ^(NSInteger disposition, NSURLCredential* credential) {
        NSMutableDictionary* record = [@{
            @"op": @"authenticationDecision", @"id": webView.mosaicWebViewID ?: @"",
            @"request": requestID ?: @"", @"disposition": @(disposition),
        } mutableCopy];
        NSDictionary* credentialRecord = MosaicHostedCredentialRecord(credential);
        if (credentialRecord.count > 0) record[@"credential"] = credentialRecord;
        MosaicHostedWebViewPublish(record);
    };

    id delegate = webView.navigationDelegate;
    SEL selector = sel_registerName("webView:didReceiveAuthenticationChallenge:completionHandler:");
    if (requestID.length > 0 && [delegate respondsToSelector:selector]) {
        ((void (*)(id, SEL, id, id, id))objc_msgSend)(
            delegate, selector, webView, challenge, [completion copy]);
    } else {
        completion(1, nil); // NSURLSessionAuthChallengePerformDefaultHandling
    }
    return YES;
}

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (MosaicHostedHandleAuthenticationPayload(payload)) return YES;
    return MosaicHostedWebViewHandleControlPayloadDownloads(payload);
}
