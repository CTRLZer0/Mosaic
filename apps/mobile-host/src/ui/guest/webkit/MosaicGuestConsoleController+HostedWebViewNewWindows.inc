/*
 * Mosaic — hosted native WebKit new-window provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: preserves WKUIDelegate's synchronous create-WebView contract while
 *         keeping the child on the normal Mosaic hosted-WebKit lifecycle. The
 *         exact WKWebViewConfiguration supplied by native WebKit is retained
 *         behind a one-shot generation-bound token and adopted only if the
 *         guest delegate returns a child facade.
 * Changelog:
 * - 2026-08-31: add bounded synchronous child-window/configuration adoption.
 * - 2026-08-31: preserve source/target WKFrameInfo snapshots for popup actions.
 */

static char MosaicHostedNativePopupConfigurationsKey;
static char MosaicHostedChildConfigurationTokensKey;
static IMP MosaicHostedPreviousNewWindowRespondsToSelectorIMP;
static const NSTimeInterval MosaicHostedNewWindowDecisionTimeout = 5.0;

static NSMutableDictionary<NSString*, NSDictionary*>*
MosaicHostedNativePopupConfigurations(MOSAICHostedWebViewManager* manager) {
    NSMutableDictionary* map = objc_getAssociatedObject(
        manager, &MosaicHostedNativePopupConfigurationsKey);
    if (map == nil) {
        map = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(manager, &MosaicHostedNativePopupConfigurationsKey, map,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return map;
}

static NSMutableDictionary<NSString*, NSString*>*
MosaicHostedChildConfigurationTokens(MOSAICHostedWebViewManager* manager) {
    NSMutableDictionary* map = objc_getAssociatedObject(
        manager, &MosaicHostedChildConfigurationTokensKey);
    if (map == nil) {
        map = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(manager, &MosaicHostedChildConfigurationTokensKey, map,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return map;
}

static NSDictionary* MosaicHostedNativeWindowFeaturesPayload(id features) {
    if (features == nil) return @{};
    NSMutableDictionary* payload = [NSMutableDictionary dictionary];
    for (NSString* key in @[ @"width", @"height", @"x", @"y", @"allowsResizing" ]) {
        id value = MosaicHostedSend0(features, key.UTF8String);
        if ([value isKindOfClass:NSNumber.class]) payload[key] = value;
    }
    return payload;
}

static id MosaicHostedWaitForSynchronousUIDecision(MOSAICHostedWebViewState* state,
                                                    NSMutableDictionary* event,
                                                    NSTimeInterval timeout) {
    if (state == nil || event == nil || !NSThread.isMainThread) return nil;
    NSString* requestID = NSUUID.UUID.UUIDString;
    event[@"request"] = requestID;

    __block BOOL completed = NO;
    __block id resolvedValue = nil;
    void (^resolver)(id) = ^(id value) {
        resolvedValue = value;
        completed = YES;
    };
    MosaicHostedUIPendingDecisions(state)[requestID] = @{
        @"resolver": [resolver copy],
        @"fallback": NSNull.null,
    };
    if (!MosaicHostedSendGuestEvent(state, event)) {
        [MosaicHostedUIPendingDecisions(state) removeObjectForKey:requestID];
        return nil;
    }

    NSDate* deadline = [NSDate dateWithTimeIntervalSinceNow:MAX(0.05, timeout)];
    while (!completed && deadline.timeIntervalSinceNow > 0.0) {
        NSTimeInterval slice = MIN(0.01, MAX(0.001, deadline.timeIntervalSinceNow));
        @autoreleasepool {
            [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode
                                  beforeDate:[NSDate dateWithTimeIntervalSinceNow:slice]];
        }
    }
    if (!completed) {
        [MosaicHostedUIPendingDecisions(state) removeObjectForKey:requestID];
        return nil;
    }
    return resolvedValue == NSNull.null ? nil : resolvedValue;
}

static BOOL MosaicHostedClearInheritedSchemeHandlers(id configuration,
                                                     NSArray<NSString*>* schemes) {
    SEL setter = sel_registerName("setURLSchemeHandler:forURLScheme:");
    if (configuration == nil || ![configuration respondsToSelector:setter])
        return schemes.count == 0;
    @try {
        for (id candidate in schemes) {
            if (![candidate isKindOfClass:NSString.class] || [candidate length] == 0) continue;
            ((void (*)(id, SEL, id, id))objc_msgSend)(
                configuration, setter, nil, [candidate lowercaseString]);
        }
        return YES;
    } @catch (__unused NSException* exception) {
        return NO;
    }
}

static BOOL MosaicHostedNewWindowRespondsToSelector(id self, SEL selector) {
    MOSAICHostedUIDelegate* delegate = (MOSAICHostedUIDelegate*)self;
    if (sel_isEqual(selector, sel_registerName(
            "webView:createWebViewWithConfiguration:forNavigationAction:windowFeatures:"))) {
        return [MosaicHostedUICapabilities(delegate.state) containsObject:@"createWindow"];
    }
    return MosaicHostedPreviousNewWindowRespondsToSelectorIMP != NULL
        ? ((BOOL (*)(id, SEL, SEL))MosaicHostedPreviousNewWindowRespondsToSelectorIMP)(
              self, @selector(respondsToSelector:), selector)
        : NO;
}

@implementation MOSAICHostedUIDelegate (MosaicHostedNewWindows)
- (id)webView:(id)webView
        createWebViewWithConfiguration:(id)configuration
        forNavigationAction:(id)action
        windowFeatures:(id)windowFeatures {
    (void)webView;
    MOSAICHostedWebViewState* state = self.state;
    MOSAICHostedWebViewManager* manager =
        ((MOSAICHostedNavigationDelegate*)state.navigationDelegate).manager;
    if (state == nil || manager == nil || configuration == nil ||
        ![MosaicHostedUICapabilities(state) containsObject:@"createWindow"]) return nil;

    NSString* token = NSUUID.UUID.UUIDString;
    MosaicHostedNativePopupConfigurations(manager)[token] = @{
        @"configuration": configuration,
        @"inputKey": state.inputKey ?: @"",
        @"parentID": state.webViewID ?: @"",
    };

    NSMutableDictionary* event = [@{
        @"kind": @"webViewUICreateWindow",
        @"configurationToken": token,
        @"windowFeatures": MosaicHostedNativeWindowFeaturesPayload(windowFeatures),
    } mutableCopy];
    NSURLRequest* request = MosaicHostedSend0(action, "request");
    [event addEntriesFromDictionary:MosaicHostedRequestPayload(request)];
    SEL downloadSelector = sel_registerName("shouldPerformDownload");
    if ([action respondsToSelector:downloadSelector]) {
        event[@"shouldPerformDownload"] = @(
            ((BOOL (*)(id, SEL))objc_msgSend)(action, downloadSelector));
    }
    NSDictionary* sourceFrame = MosaicHostedFrameSnapshotPayload(
        state, MosaicHostedSend0(action, "sourceFrame"));
    if (sourceFrame.count > 0) event[@"sourceFrame"] = sourceFrame;
    NSDictionary* targetFrame = MosaicHostedFrameSnapshotPayload(
        state, MosaicHostedSend0(action, "targetFrame"));
    if (targetFrame.count > 0) event[@"targetFrame"] = targetFrame;

    id result = MosaicHostedWaitForSynchronousUIDecision(
        state, event, MosaicHostedNewWindowDecisionTimeout);
    NSString* childID = [result isKindOfClass:NSDictionary.class] &&
        [result[@"webViewID"] isKindOfClass:NSString.class] ? result[@"webViewID"] : nil;
    if (childID.length == 0) {
        [MosaicHostedNativePopupConfigurations(manager) removeObjectForKey:token];
        return nil;
    }

    MOSAICHostedWebViewState* child = manager.states[childID];
    NSDate* deadline = [NSDate dateWithTimeIntervalSinceNow:0.25];
    while (child == nil && deadline.timeIntervalSinceNow > 0.0) {
        [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode
                              beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.005]];
        child = manager.states[childID];
    }
    [MosaicHostedNativePopupConfigurations(manager) removeObjectForKey:token];
    if (child == nil || ![child.inputKey isEqualToString:state.inputKey]) return nil;
    return child.webView;
}
@end

@interface MOSAICHostedWebViewManager (MosaicHostedNewWindows)
- (void)mosaic_newWindowHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedNewWindows)
- (void)mosaic_newWindowHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    NSString* webViewID = [record[@"id"] isKindOfClass:NSString.class] ? record[@"id"] : nil;

    if ([op isEqualToString:@"hostConfigurationToken"] && webViewID.length > 0) {
        NSString* token = [record[@"configurationToken"] isKindOfClass:NSString.class]
            ? record[@"configurationToken"] : nil;
        NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class]
            ? record[@"inputKey"] : nil;
        NSDictionary* native = token.length > 0
            ? MosaicHostedNativePopupConfigurations(self)[token] : nil;
        NSDictionary* pendingCreate = MosaicHostedPendingCreates(self)[webViewID];
        NSString* createKey = [pendingCreate[@"inputKey"] isKindOfClass:NSString.class]
            ? pendingCreate[@"inputKey"] : nil;
        if (native == nil || pendingCreate == nil || inputKey.length == 0 ||
            ![inputKey isEqualToString:createKey] ||
            ![inputKey isEqualToString:native[@"inputKey"]]) return;
        MosaicHostedChildConfigurationTokens(self)[webViewID] = token;
        return;
    }

    if ([op isEqualToString:@"webViewConfiguration"] && webViewID.length > 0) {
        NSString* token = MosaicHostedChildConfigurationTokens(self)[webViewID];
        if (token.length > 0) {
            NSDictionary* native = MosaicHostedNativePopupConfigurations(self)[token];
            NSDictionary* pendingCreate = MosaicHostedPendingCreates(self)[webViewID];
            NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class]
                ? record[@"inputKey"] : nil;
            NSString* createKey = [pendingCreate[@"inputKey"] isKindOfClass:NSString.class]
                ? pendingCreate[@"inputKey"] : nil;
            if (native == nil || pendingCreate == nil || inputKey.length == 0 ||
                ![inputKey isEqualToString:createKey] ||
                ![inputKey isEqualToString:native[@"inputKey"]]) {
                [MosaicHostedChildConfigurationTokens(self) removeObjectForKey:webViewID];
                [MosaicHostedNativePopupConfigurations(self) removeObjectForKey:token];
                return;
            }

            NSArray<NSDictionary*>* buffered =
                [MosaicHostedPendingRecords(self)[webViewID] copy] ?: @[];
            [MosaicHostedPendingCreates(self) removeObjectForKey:webViewID];
            [MosaicHostedPendingRecords(self) removeObjectForKey:webViewID];
            [MosaicHostedChildConfigurationTokens(self) removeObjectForKey:webViewID];

            id configuration = native[@"configuration"];
            NSArray* schemes = [pendingCreate[@"schemes"] isKindOfClass:NSArray.class]
                ? pendingCreate[@"schemes"] : @[];
            BOOL schemesReady = MosaicHostedClearInheritedSchemeHandlers(configuration, schemes);
            BOOL materialized = schemesReady &&
                MosaicHostedMaterializeNativeWebViewWithConfiguration(
                    self, pendingCreate, configuration);
            if (materialized) {
                for (NSDictionary* queued in buffered)
                    [self mosaic_newWindowHandleRecord:queued];
            }
            [MosaicHostedNativePopupConfigurations(self) removeObjectForKey:token];
            return;
        }
    }

    if ([op isEqualToString:@"destroy"] && webViewID.length > 0) {
        NSString* token = MosaicHostedChildConfigurationTokens(self)[webViewID];
        if (token.length > 0)
            [MosaicHostedNativePopupConfigurations(self) removeObjectForKey:token];
        [MosaicHostedChildConfigurationTokens(self) removeObjectForKey:webViewID];
    }
    [self mosaic_newWindowHandleRecord:record];
}
@end

static void MosaicHostedInstallNewWindowProvider(void) {
    Class delegateClass = NSClassFromString(@"MOSAICHostedUIDelegate");
    if (delegateClass != Nil) {
        Method responds = class_getInstanceMethod(delegateClass, @selector(respondsToSelector:));
        if (responds != NULL) {
            MosaicHostedPreviousNewWindowRespondsToSelectorIMP = method_getImplementation(responds);
            method_setImplementation(responds, (IMP)MosaicHostedNewWindowRespondsToSelector);
        }
    }
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass,
        @selector(mosaic_newWindowHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
