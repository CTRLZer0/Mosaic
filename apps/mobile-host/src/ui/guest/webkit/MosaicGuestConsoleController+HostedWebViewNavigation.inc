/*
 * Mosaic — hosted native WebKit navigation-state provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: forwards native loading/progress KVO and provisional navigation
 *         callbacks while keeping WKWebView itself authoritative.
 * Changelog:
 * - 2026-08-31: initial loading/progress/start/redirect/stop provider.
 */

static char MosaicHostedNavigationObserverKey;
static const void* MosaicHostedNavigationObserverContext = &MosaicHostedNavigationObserverContext;

static double MosaicHostedSendDouble0(id target, const char* selectorName) {
    if (target == nil) return 0.0;
    SEL selector = sel_registerName(selectorName);
    if (![target respondsToSelector:selector]) return 0.0;
    return ((double (*)(id, SEL))objc_msgSend)(target, selector);
}

static BOOL MosaicHostedNativeLoading(id webView) {
    SEL selector = sel_registerName("isLoading");
    return webView != nil && [webView respondsToSelector:selector]
        ? ((BOOL (*)(id, SEL))objc_msgSend)(webView, selector) : NO;
}

static void MosaicHostedSendLoadingState(MOSAICHostedWebViewState* state) {
    if (state == nil || state.webView == nil) return;
    NSURL* url = MosaicHostedSend0(state.webView, "URL");
    MosaicHostedSendGuestEvent(state, [@{
        @"kind": @"webViewLoadingState",
        @"loading": @(MosaicHostedNativeLoading(state.webView)),
        @"estimatedProgress": @(MosaicHostedSendDouble0(state.webView, "estimatedProgress")),
        @"url": url.absoluteString ?: @"",
    } mutableCopy]);
}

@interface MOSAICHostedNavigationStateObserver : NSObject
@property(nonatomic, weak) MOSAICHostedWebViewState* state;
@end
@implementation MOSAICHostedNavigationStateObserver
- (void)observeValueForKeyPath:(NSString*)keyPath
                      ofObject:(id)object
                        change:(NSDictionary*)change
                       context:(void*)context {
    (void)object; (void)change;
    if (context == MosaicHostedNavigationObserverContext &&
        ([keyPath isEqualToString:@"loading"] || [keyPath isEqualToString:@"estimatedProgress"])) {
        MosaicHostedSendLoadingState(self.state);
        return;
    }
    [super observeValueForKeyPath:keyPath ofObject:object change:change context:context];
}
@end

static void MosaicHostedAttachNavigationObserver(MOSAICHostedWebViewState* state) {
    if (state == nil || state.webView == nil ||
        objc_getAssociatedObject(state, &MosaicHostedNavigationObserverKey) != nil) return;
    MOSAICHostedNavigationStateObserver* observer = [MOSAICHostedNavigationStateObserver new];
    observer.state = state;
    @try {
        [state.webView addObserver:observer forKeyPath:@"loading"
                           options:NSKeyValueObservingOptionInitial | NSKeyValueObservingOptionNew
                           context:(void*)MosaicHostedNavigationObserverContext];
        [state.webView addObserver:observer forKeyPath:@"estimatedProgress"
                           options:NSKeyValueObservingOptionInitial | NSKeyValueObservingOptionNew
                           context:(void*)MosaicHostedNavigationObserverContext];
        objc_setAssociatedObject(state, &MosaicHostedNavigationObserverKey, observer,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    } @catch (__unused NSException* exception) {}
}

static void MosaicHostedDetachNavigationObserver(MOSAICHostedWebViewState* state) {
    MOSAICHostedNavigationStateObserver* observer =
        objc_getAssociatedObject(state, &MosaicHostedNavigationObserverKey);
    if (observer == nil || state.webView == nil) return;
    @try {
        [state.webView removeObserver:observer forKeyPath:@"loading"
                              context:(void*)MosaicHostedNavigationObserverContext];
        [state.webView removeObserver:observer forKeyPath:@"estimatedProgress"
                              context:(void*)MosaicHostedNavigationObserverContext];
    } @catch (__unused NSException* exception) {}
    objc_setAssociatedObject(state, &MosaicHostedNavigationObserverKey, nil,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

@implementation MOSAICHostedNavigationDelegate (MosaicHostedNavigationState)
- (void)webView:(id)webView didStartProvisionalNavigation:(id)navigation {
    (void)navigation;
    NSURL* url = MosaicHostedSend0(webView, "URL");
    MosaicHostedSendGuestEvent(self.state, [@{
        @"kind": @"webViewNavigationEvent", @"event": @"start",
        @"url": url.absoluteString ?: @"", @"loading": @YES,
    } mutableCopy]);
    MosaicHostedSendLoadingState(self.state);
}
- (void)webView:(id)webView didReceiveServerRedirectForProvisionalNavigation:(id)navigation {
    (void)navigation;
    NSURL* url = MosaicHostedSend0(webView, "URL");
    MosaicHostedSendGuestEvent(self.state, [@{
        @"kind": @"webViewNavigationEvent", @"event": @"redirect",
        @"url": url.absoluteString ?: @"", @"loading": @YES,
    } mutableCopy]);
    MosaicHostedSendLoadingState(self.state);
}
- (void)mosaic_webView:(id)webView
        didFailProvisionalNavigation:(id)navigation
        withError:(NSError*)error {
    (void)navigation;
    NSURL* url = MosaicHostedSend0(webView, "URL");
    MosaicHostedSendGuestEvent(self.state, [@{
        @"kind": @"webViewNavigationEvent", @"event": @"provisionalFail",
        @"url": url.absoluteString ?: @"", @"loading": @NO,
        @"error": error.localizedDescription ?: @"provisional navigation failed",
    } mutableCopy]);
    MosaicHostedSendLoadingState(self.state);
}
@end

@interface MOSAICHostedWebViewManager (MosaicHostedNavigationStateProvider)
- (void)mosaic_navigationStateHandleRecord:(NSDictionary*)record;
@end
@implementation MOSAICHostedWebViewManager (MosaicHostedNavigationStateProvider)
- (void)mosaic_navigationStateHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    MOSAICHostedWebViewState* state = [self stateForRecord:record];
    if (state != nil) MosaicHostedAttachNavigationObserver(state);
    if ([op isEqualToString:@"stopLoading"]) {
        NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class] ? record[@"inputKey"] : nil;
        if (state == nil || inputKey.length == 0 || ![inputKey isEqualToString:state.inputKey]) return;
        SEL selector = sel_registerName("stopLoading");
        if ([state.webView respondsToSelector:selector])
            ((void (*)(id, SEL))objc_msgSend)(state.webView, selector);
        MosaicHostedSendLoadingState(state);
        return;
    }
    if ([op isEqualToString:@"destroy"] && state != nil) MosaicHostedDetachNavigationObserver(state);
    [self mosaic_navigationStateHandleRecord:record];
}
@end

__attribute__((constructor))
static void MosaicHostedInstallNavigationStateProvider(void) {
    Class delegateClass = NSClassFromString(@"MOSAICHostedNavigationDelegate");
    if (delegateClass != Nil) {
        Method original = class_getInstanceMethod(delegateClass,
            sel_registerName("webView:didFailProvisionalNavigation:withError:"));
        Method replacement = class_getInstanceMethod(delegateClass,
            @selector(mosaic_webView:didFailProvisionalNavigation:withError:));
        if (original != NULL && replacement != NULL) method_exchangeImplementations(original, replacement);
    }
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass != Nil) {
        Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
        Method replacement = class_getInstanceMethod(managerClass,
            @selector(mosaic_navigationStateHandleRecord:));
        if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
    }
}
