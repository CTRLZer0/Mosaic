/*
 * Mosaic — hosted native WebKit creation configuration
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: buffers the facade's creation records until the deterministic
 *         configuration envelope arrives, then materializes the single native
 *         iPadOS WKWebView. The materialization helper also accepts an already
 *         prepared native configuration for WebKit-created child windows.
 *
 * Changelog:
 * - 2026-09-01: leave all native-view mounting to the presentation provider.
 * - 2026-08-31: preserve explicit WKProcessPool sharing per runner lease.
 * - 2026-08-31: share one native materialization path with hosted child windows.
 * - 2026-08-31: replace timed/global WKWebView data-store hooking with an
 *               explicit slot-bound pre-init configuration state machine.
 */

static char MosaicHostedPendingCreatesKey;
static char MosaicHostedPendingRecordsKey;
static char MosaicHostedNativeProcessPoolsKey;
static const NSUInteger MosaicHostedMaximumPendingCreationRecords = 256;

static NSMutableDictionary<NSString*, NSDictionary*>* MosaicHostedPendingCreates(id manager) {
    NSMutableDictionary* value = objc_getAssociatedObject(manager, &MosaicHostedPendingCreatesKey);
    if (value == nil) {
        value = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(manager, &MosaicHostedPendingCreatesKey, value,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return value;
}

static NSMutableDictionary<NSString*, NSMutableArray<NSDictionary*>*>*
MosaicHostedPendingRecords(id manager) {
    NSMutableDictionary* value = objc_getAssociatedObject(manager, &MosaicHostedPendingRecordsKey);
    if (value == nil) {
        value = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(manager, &MosaicHostedPendingRecordsKey, value,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return value;
}

static NSMutableDictionary<NSString*, id>* MosaicHostedNativeProcessPools(id manager) {
    NSMutableDictionary* value = objc_getAssociatedObject(manager, &MosaicHostedNativeProcessPoolsKey);
    if (value == nil) {
        value = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(manager, &MosaicHostedNativeProcessPoolsKey, value,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return value;
}

static BOOL MosaicHostedSetNativeBool(id target, const char* selectorName, BOOL value) {
    if (target == nil) return NO;
    SEL selector = sel_registerName(selectorName);
    if (![target respondsToSelector:selector]) return NO;
    ((void (*)(id, SEL, BOOL))objc_msgSend)(target, selector, value);
    return YES;
}

static BOOL MosaicHostedApplyNativeKVC(id target, NSString* key, id value) {
    if (target == nil || key.length == 0) return NO;
    @try {
        [target setValue:(value == NSNull.null ? nil : value) forKey:key];
        return YES;
    } @catch (__unused NSException* exception) {
        return NO;
    }
}

static BOOL MosaicHostedApplyNativeProcessPool(MOSAICHostedWebViewManager* manager,
                                               id configuration,
                                               NSDictionary* envelope,
                                               NSString* inputKey) {
    NSString* poolID = [envelope[@"processPoolID"] isKindOfClass:NSString.class]
        ? envelope[@"processPoolID"] : nil;
    if (poolID.length == 0) return YES;
    if (inputKey.length == 0 || [[NSUUID alloc] initWithUUIDString:poolID] == nil) return NO;

    NSString* cacheKey = [NSString stringWithFormat:@"%@/%@", inputKey, poolID];
    NSMutableDictionary<NSString*, id>* pools = MosaicHostedNativeProcessPools(manager);
    id pool = pools[cacheKey];
    if (pool == nil) {
        Class poolClass = NSClassFromString(@"WKProcessPool");
        if (poolClass == Nil) return NO;
        pool = ((id (*)(id, SEL))objc_msgSend)(poolClass, @selector(new));
        if (pool == nil) return NO;
        pools[cacheKey] = pool;
    }
    SEL setter = sel_registerName("setProcessPool:");
    if (![configuration respondsToSelector:setter]) return NO;
    ((void (*)(id, SEL, id))objc_msgSend)(configuration, setter, pool);
    return YES;
}

static BOOL MosaicHostedApplyNativeCreationConfiguration(MOSAICHostedWebViewManager* manager,
                                                         id configuration,
                                                         NSDictionary* envelope,
                                                         NSString* inputKey) {
    if (manager == nil || configuration == nil ||
        ![envelope isKindOfClass:NSDictionary.class] || inputKey.length == 0) return NO;

    if (!MosaicHostedApplyNativeProcessPool(manager, configuration, envelope, inputKey))
        return NO;

    NSDictionary* dataStore = [envelope[@"dataStore"] isKindOfClass:NSDictionary.class]
        ? envelope[@"dataStore"] : @{};
    NSString* mode = [dataStore[@"mode"] isKindOfClass:NSString.class]
        ? dataStore[@"mode"] : @"default";
    if (![mode isEqualToString:@"default"]) {
        Class storeClass = NSClassFromString(@"WKWebsiteDataStore");
        id nativeStore = nil;
        if ([mode isEqualToString:@"nonPersistent"]) {
            SEL selector = sel_registerName("nonPersistentDataStore");
            if ([storeClass respondsToSelector:selector])
                nativeStore = ((id (*)(id, SEL))objc_msgSend)(storeClass, selector);
        } else if ([mode isEqualToString:@"identifier"]) {
            NSString* text = [dataStore[@"identifier"] isKindOfClass:NSString.class]
                ? dataStore[@"identifier"] : nil;
            NSUUID* identifier = text.length > 0 ? [[NSUUID alloc] initWithUUIDString:text] : nil;
            SEL selector = sel_registerName("dataStoreForIdentifier:");
            if (identifier != nil && [storeClass respondsToSelector:selector])
                nativeStore = ((id (*)(id, SEL, id))objc_msgSend)(storeClass, selector, identifier);
        } else {
            return NO;
        }
        SEL setter = sel_registerName("setWebsiteDataStore:");
        if (nativeStore == nil || ![configuration respondsToSelector:setter]) return NO;
        ((void (*)(id, SEL, id))objc_msgSend)(configuration, setter, nativeStore);
    }

    id webpagePreferences = MosaicHostedSend0(configuration, "defaultWebpagePreferences");
    if (envelope[@"javascript"] != nil) {
        MosaicHostedSetNativeBool(webpagePreferences, "setAllowsContentJavaScript:",
                                  [envelope[@"javascript"] boolValue]);
    }

    id preferences = MosaicHostedSend0(configuration, "preferences");
    if (envelope[@"elementFullscreenEnabled"] != nil) {
        MosaicHostedSetNativeBool(preferences, "setElementFullscreenEnabled:",
                                  [envelope[@"elementFullscreenEnabled"] boolValue]);
    }

    if ([envelope[@"mediaTypesRequiringUserActionForPlayback"]
            respondsToSelector:@selector(unsignedIntegerValue)]) {
        SEL selector = sel_registerName("setMediaTypesRequiringUserActionForPlayback:");
        if ([configuration respondsToSelector:selector]) {
            ((void (*)(id, SEL, NSUInteger))objc_msgSend)(
                configuration, selector,
                [envelope[@"mediaTypesRequiringUserActionForPlayback"] unsignedIntegerValue]);
        }
    }
    if (envelope[@"limitsNavigationsToAppBoundDomains"] != nil) {
        MosaicHostedSetNativeBool(configuration, "setLimitsNavigationsToAppBoundDomains:",
                                  [envelope[@"limitsNavigationsToAppBoundDomains"] boolValue]);
    }

    NSDictionary* preferenceValues = [envelope[@"preferences"] isKindOfClass:NSDictionary.class]
        ? envelope[@"preferences"] : @{};
    NSSet<NSString*>* allowedPreferenceKeys = [NSSet setWithArray:@[
        @"allowsPictureInPictureMediaPlayback",
        @"fullScreenEnabled",
        @"inactiveSchedulingPolicy",
        @"tabFocusesLinks",
        @"developerExtrasEnabled",
    ]];
    [preferenceValues enumerateKeysAndObjectsUsingBlock:^(id key, id value, BOOL* stop) {
        (void)stop;
        if (![key isKindOfClass:NSString.class] || ![allowedPreferenceKeys containsObject:key]) return;
        if (![value isKindOfClass:NSString.class] && ![value isKindOfClass:NSNumber.class] &&
            value != NSNull.null) return;
        if ([key isEqualToString:@"allowsPictureInPictureMediaPlayback"] &&
            [value respondsToSelector:@selector(boolValue)]) {
            if (MosaicHostedSetNativeBool(configuration,
                    "setAllowsPictureInPictureMediaPlayback:", [value boolValue])) return;
        }
        (void)MosaicHostedApplyNativeKVC(preferences, key, value);
    }];

    NSDictionary* configurationValues =
        [envelope[@"configurationValues"] isKindOfClass:NSDictionary.class]
        ? envelope[@"configurationValues"] : @{};
    NSSet<NSString*>* allowedConfigurationKeys = [NSSet setWithArray:@[
        @"drawsBackground",
        @"allowsInlineMediaPlayback",
    ]];
    [configurationValues enumerateKeysAndObjectsUsingBlock:^(id key, id value, BOOL* stop) {
        (void)stop;
        if (![key isKindOfClass:NSString.class] || ![allowedConfigurationKeys containsObject:key]) return;
        if (![value isKindOfClass:NSString.class] && ![value isKindOfClass:NSNumber.class] &&
            value != NSNull.null) return;
        if ([key isEqualToString:@"allowsInlineMediaPlayback"] &&
            [value respondsToSelector:@selector(boolValue)] &&
            MosaicHostedSetNativeBool(configuration, "setAllowsInlineMediaPlayback:",
                                      [value boolValue])) return;
        (void)MosaicHostedApplyNativeKVC(configuration, key, value);
    }];
    return YES;
}

static BOOL MosaicHostedMaterializeNativeWebViewWithConfiguration(
    MOSAICHostedWebViewManager* manager,
    NSDictionary* create,
    id configuration) {
    if (!MosaicHostedLoadNativeWebKit() || configuration == nil) {
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            @"Hosted WebKit unavailable: native configuration could not be materialized"];
        return NO;
    }

    NSString* webViewID = [create[@"id"] isKindOfClass:NSString.class] ? create[@"id"] : nil;
    NSString* inputKey = [create[@"inputKey"] isKindOfClass:NSString.class] ? create[@"inputKey"] : nil;
    NSUInteger slotIndex = NSNotFound;
    uint64_t generation = 0;
    if (webViewID.length == 0 || inputKey.length == 0 ||
        !MOSAICRunnerTransportKeyParse(inputKey, &slotIndex, &generation) ||
        MOSAICRunnerAppGroupForInputKey(inputKey).length == 0 ||
        manager.states[webViewID] != nil) {
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            @"Hosted WebKit rejected create with stale/malformed runner lease"];
        return NO;
    }

    Class webViewClass = NSClassFromString(@"WKWebView");
    id userContentController = MosaicHostedSend0(configuration, "userContentController");

    MOSAICHostedWebViewState* state = [MOSAICHostedWebViewState new];
    state.webViewID = webViewID;
    state.inputKey = inputKey;
    state.configuration = configuration;
    state.userContentController = userContentController;

    NSArray* schemes = [create[@"schemes"] isKindOfClass:NSArray.class] ? create[@"schemes"] : @[];
    for (id candidate in schemes) {
        if (![candidate isKindOfClass:NSString.class] || [candidate length] == 0) continue;
        NSString* scheme = [candidate lowercaseString];
        MOSAICHostedSchemeHandler* handler = [MOSAICHostedSchemeHandler new];
        handler.manager = manager;
        handler.state = state;
        handler.scheme = scheme;
        state.schemeHandlers[scheme] = handler;
        SEL selector = sel_registerName("setURLSchemeHandler:forURLScheme:");
        if ([configuration respondsToSelector:selector])
            ((void (*)(id, SEL, id, id))objc_msgSend)(configuration, selector, handler, scheme);
    }

    CGFloat width = [create[@"width"] doubleValue];
    CGFloat height = [create[@"height"] doubleValue];
    CGFloat x = [create[@"x"] doubleValue];
    CGFloat y = [create[@"y"] doubleValue];
    state.fillsHostView = width <= 1.0 || height <= 1.0;
    // Creation and presentation are separate responsibilities. Full-canvas
    // WebViews start detached at zero size; the presentation adapter assigns
    // guestCanvasView.bounds after state registration. Embedded views retain
    // only their guest-logical rectangle until that adapter maps it to UIKit.
    CGRect frame = state.fillsHostView ? CGRectZero : CGRectMake(x, y, width, height);
    id allocated = ((id (*)(id, SEL))objc_msgSend)(webViewClass, @selector(alloc));
    SEL initSelector = sel_registerName("initWithFrame:configuration:");
    id nativeWebView = ((id (*)(id, SEL, CGRect, id))objc_msgSend)(
        allocated, initSelector, frame, configuration);
    if (![nativeWebView isKindOfClass:UIView.class]) return NO;

    state.webView = nativeWebView;
    if (state.fillsHostView) {
        state.webView.autoresizingMask = UIViewAutoresizingFlexibleWidth |
                                         UIViewAutoresizingFlexibleHeight;
    }

    MOSAICHostedNavigationDelegate* navigation = [MOSAICHostedNavigationDelegate new];
    navigation.manager = manager;
    navigation.state = state;
    state.navigationDelegate = navigation;
    MosaicHostedSendObject(nativeWebView, "setNavigationDelegate:", navigation);

    // The materializer owns native WebKit construction only. Do not mount the
    // view in the controller root or mutate console visibility here; the single
    // presentation adapter decides if/where current main can present it.
    manager.states[webViewID] = state;

    MosaicHostedAttachTitleObserver(manager, state);
    MosaicHostedSendStateSnapshot(state);
    [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
        [NSString stringWithFormat:
            @"Hosted native WebKit materialized id=%@ slot=%lu generation=%llu",
            webViewID, (unsigned long)slotIndex, (unsigned long long)generation]];
    return YES;
}

static BOOL MosaicHostedMaterializeConfiguredWebView(MOSAICHostedWebViewManager* manager,
                                                     NSDictionary* create,
                                                     NSDictionary* envelope) {
    if (!MosaicHostedLoadNativeWebKit()) return NO;
    Class configurationClass = NSClassFromString(@"WKWebViewConfiguration");
    id configuration = ((id (*)(id, SEL))objc_msgSend)(configurationClass, @selector(new));
    NSString* inputKey = [create[@"inputKey"] isKindOfClass:NSString.class]
        ? create[@"inputKey"] : nil;
    if (!MosaicHostedApplyNativeCreationConfiguration(
            manager, configuration, envelope, inputKey)) {
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            @"Hosted WebKit rejected unsupported native creation configuration"];
        return NO;
    }
    return MosaicHostedMaterializeNativeWebViewWithConfiguration(manager, create, configuration);
}

@interface MOSAICHostedWebViewManager (MosaicHostedCreationConfiguration)
- (void)mosaic_configurationHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedCreationConfiguration)
- (void)mosaic_configurationHandleRecord:(NSDictionary*)record {
    if (![record isKindOfClass:NSDictionary.class] || [record[@"version"] integerValue] != 1) return;
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    NSString* webViewID = [record[@"id"] isKindOfClass:NSString.class] ? record[@"id"] : nil;

    if ([op isEqualToString:@"create"] && webViewID.length > 0) {
        NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class] ? record[@"inputKey"] : nil;
        NSUInteger slotIndex = NSNotFound;
        uint64_t generation = 0;
        if (inputKey.length == 0 ||
            !MOSAICRunnerTransportKeyParse(inputKey, &slotIndex, &generation) ||
            MOSAICRunnerAppGroupForInputKey(inputKey).length == 0 ||
            MosaicHostedPendingCreates(self)[webViewID] != nil || self.states[webViewID] != nil) {
            return;
        }
        MosaicHostedPendingCreates(self)[webViewID] = [record copy];
        MosaicHostedPendingRecords(self)[webViewID] = [NSMutableArray array];
        return;
    }

    NSDictionary* pendingCreate = webViewID.length > 0
        ? MosaicHostedPendingCreates(self)[webViewID] : nil;
    if (pendingCreate != nil) {
        NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class] ? record[@"inputKey"] : nil;
        NSString* createKey = [pendingCreate[@"inputKey"] isKindOfClass:NSString.class]
            ? pendingCreate[@"inputKey"] : nil;
        if (inputKey.length == 0 || ![inputKey isEqualToString:createKey]) return;

        if ([op isEqualToString:@"webViewConfiguration"]) {
            NSDictionary* envelope = [record[@"configuration"] isKindOfClass:NSDictionary.class]
                ? record[@"configuration"] : nil;
            NSArray<NSDictionary*>* buffered = [MosaicHostedPendingRecords(self)[webViewID] copy] ?: @[];
            [MosaicHostedPendingCreates(self) removeObjectForKey:webViewID];
            [MosaicHostedPendingRecords(self) removeObjectForKey:webViewID];
            if (envelope == nil || !MosaicHostedMaterializeConfiguredWebView(self, pendingCreate, envelope))
                return;
            for (NSDictionary* queued in buffered) [self mosaic_configurationHandleRecord:queued];
            return;
        }

        if ([op isEqualToString:@"destroy"]) {
            [MosaicHostedPendingCreates(self) removeObjectForKey:webViewID];
            [MosaicHostedPendingRecords(self) removeObjectForKey:webViewID];
            return;
        }

        NSMutableArray<NSDictionary*>* buffered = MosaicHostedPendingRecords(self)[webViewID];
        if (buffered.count >= MosaicHostedMaximumPendingCreationRecords) {
            [MosaicHostedPendingCreates(self) removeObjectForKey:webViewID];
            [MosaicHostedPendingRecords(self) removeObjectForKey:webViewID];
            [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
                @"Hosted WebKit rejected excessive pre-create configuration backlog"];
            return;
        }
        [buffered addObject:[record copy]];
        return;
    }

    if ([op isEqualToString:@"webViewConfiguration"]) return;
    [self mosaic_configurationHandleRecord:record];
}
@end

__attribute__((constructor))
static void MosaicHostedInstallCreationConfigurationProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass,
        @selector(mosaic_configurationHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
