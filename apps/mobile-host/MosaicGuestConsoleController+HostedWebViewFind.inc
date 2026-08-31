/*
 * Mosaic — hosted native WebKit find-in-page provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: executes WKWebView findString on native iPadOS WebKit and returns
 *         only the framework result to the generation-bound guest.
 * Changelog:
 * - 2026-08-31: initial native find provider.
 */

@interface MOSAICHostedWebViewManager (MosaicHostedFindProvider)
- (void)mosaic_findHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedFindProvider)
- (void)mosaic_findHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    if (![op isEqualToString:@"findString"]) {
        [self mosaic_findHandleRecord:record];
        return;
    }
    MOSAICHostedWebViewState* state = [self stateForRecord:record];
    NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class]
        ? record[@"inputKey"] : nil;
    NSString* requestID = [record[@"request"] isKindOfClass:NSString.class]
        ? record[@"request"] : nil;
    NSString* string = [record[@"string"] isKindOfClass:NSString.class]
        ? record[@"string"] : @"";
    if (state == nil || inputKey.length == 0 || ![inputKey isEqualToString:state.inputKey] ||
        requestID.length == 0) return;

    Class configurationClass = NSClassFromString(@"WKFindConfiguration");
    id configuration = configurationClass != Nil
        ? ((id (*)(id, SEL))objc_msgSend)(configurationClass, @selector(new)) : nil;
    if (configuration != nil) {
        MosaicHostedSetNativeBool(configuration, "setBackwards:", [record[@"backwards"] boolValue]);
        MosaicHostedSetNativeBool(configuration, "setCaseSensitive:", [record[@"caseSensitive"] boolValue]);
        MosaicHostedSetNativeBool(configuration, "setWraps:", [record[@"wraps"] boolValue]);
    }
    SEL selector = sel_registerName("findString:withConfiguration:completionHandler:");
    if (configuration == nil || ![state.webView respondsToSelector:selector]) {
        MosaicHostedSendGuestEvent(state, [@{
            @"kind": @"webViewFindResult",
            @"request": requestID,
            @"matchFound": @NO,
        } mutableCopy]);
        return;
    }
    __weak MOSAICHostedWebViewState* weakState = state;
    void (^completion)(id) = ^(id result) {
        MOSAICHostedWebViewState* strongState = weakState;
        if (strongState == nil) return;
        BOOL matchFound = NO;
        SEL matchSelector = sel_registerName("matchFound");
        if ([result respondsToSelector:matchSelector])
            matchFound = ((BOOL (*)(id, SEL))objc_msgSend)(result, matchSelector);
        MosaicHostedSendGuestEvent(strongState, [@{
            @"kind": @"webViewFindResult",
            @"request": requestID,
            @"matchFound": @(matchFound),
        } mutableCopy]);
    };
    ((void (*)(id, SEL, id, id, id))objc_msgSend)(
        state.webView, selector, string, configuration, [completion copy]);
}
@end

__attribute__((constructor))
static void MosaicHostedInstallFindProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass, @selector(mosaic_findHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
