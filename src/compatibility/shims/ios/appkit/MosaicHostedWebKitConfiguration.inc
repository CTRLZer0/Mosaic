/*
 * Mosaic — hosted WebKit creation configuration bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: snapshots the desktop WebKit configuration after the Mosaic facade
 *         has assigned its WebView identity. The host buffers the preceding
 *         create/scripts records until this envelope arrives, then configures
 *         the one native iPadOS WKWebView before materialization.
 *
 * Changelog:
 * - 2026-08-31: preserve explicit WKProcessPool sharing through an opaque ID.
 * - 2026-08-31: replace timed data-store negotiation with a deterministic,
 *               allowlisted creation-configuration envelope.
 */

#import <objc/runtime.h>

static char MosaicHostedStoreModeKey;
static char MosaicHostedStoreIdentifierKey;
static char MosaicHostedMediaTypesKey;
static char MosaicHostedAppBoundDomainsKey;

static NSDictionary<NSString*, id>* MosaicHostedAllowlistedValues(
    NSDictionary<NSString*, id>* source,
    NSArray<NSString*>* keys) {
    if (![source isKindOfClass:NSDictionary.class] || source.count == 0) return @{};
    NSMutableDictionary<NSString*, id>* result = [NSMutableDictionary dictionary];
    for (NSString* key in keys) {
        id value = source[key];
        if (value == nil) continue;
        if ([value isKindOfClass:NSString.class] || [value isKindOfClass:NSNumber.class] ||
            value == NSNull.null) {
            result[key] = value;
        }
    }
    return result;
}

@interface WKWebsiteDataStore (MosaicHostedCreationMetadata)
+ (instancetype)mosaic_configurationNonPersistentDataStore;
+ (instancetype)mosaic_configurationDataStoreForIdentifier:(NSUUID*)identifier;
@end

@implementation WKWebsiteDataStore (MosaicHostedCreationMetadata)
+ (instancetype)mosaic_configurationNonPersistentDataStore {
    WKWebsiteDataStore* store = [self mosaic_configurationNonPersistentDataStore];
    if (store != nil) {
        objc_setAssociatedObject(store, &MosaicHostedStoreModeKey, @"nonPersistent",
                                 OBJC_ASSOCIATION_COPY_NONATOMIC);
    }
    return store;
}

+ (instancetype)mosaic_configurationDataStoreForIdentifier:(NSUUID*)identifier {
    WKWebsiteDataStore* store = [self mosaic_configurationDataStoreForIdentifier:identifier];
    if (store != nil) {
        objc_setAssociatedObject(store, &MosaicHostedStoreModeKey, @"identifier",
                                 OBJC_ASSOCIATION_COPY_NONATOMIC);
        if (identifier != nil) {
            objc_setAssociatedObject(store, &MosaicHostedStoreIdentifierKey,
                                     identifier.UUIDString, OBJC_ASSOCIATION_COPY_NONATOMIC);
        }
    }
    return store;
}
@end

@interface WKWebViewConfiguration (MosaicHostedCreationMetadata)
- (void)mosaic_configurationSetMediaTypesRequiringUserActionForPlayback:(NSUInteger)types;
- (void)mosaic_configurationSetLimitsNavigationsToAppBoundDomains:(BOOL)value;
@end

@implementation WKWebViewConfiguration (MosaicHostedCreationMetadata)
- (void)mosaic_configurationSetMediaTypesRequiringUserActionForPlayback:(NSUInteger)types {
    objc_setAssociatedObject(self, &MosaicHostedMediaTypesKey, @(types),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    [self mosaic_configurationSetMediaTypesRequiringUserActionForPlayback:types];
}

- (void)mosaic_configurationSetLimitsNavigationsToAppBoundDomains:(BOOL)value {
    objc_setAssociatedObject(self, &MosaicHostedAppBoundDomainsKey, @(value),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    [self mosaic_configurationSetLimitsNavigationsToAppBoundDomains:value];
}
@end

@interface WKWebView (MosaicHostedCreationConfiguration)
- (instancetype)mosaic_configurationInitWithFrame:(CGRect)frame
                                      configuration:(WKWebViewConfiguration*)configuration;
@end

@implementation WKWebView (MosaicHostedCreationConfiguration)
- (instancetype)mosaic_configurationInitWithFrame:(CGRect)frame
                                      configuration:(WKWebViewConfiguration*)configuration {
    WKWebView* webView = [self mosaic_configurationInitWithFrame:frame configuration:configuration];
    if (webView.mosaicWebViewID.length == 0) return webView;

    WKWebViewConfiguration* liveConfiguration = webView.configuration;
    WKWebsiteDataStore* store = liveConfiguration.websiteDataStore;
    NSString* storeMode = objc_getAssociatedObject(store, &MosaicHostedStoreModeKey) ?: @"default";
    NSString* storeIdentifier = objc_getAssociatedObject(store, &MosaicHostedStoreIdentifierKey);

    NSMutableDictionary<NSString*, id>* storeRecord = [@{ @"mode": storeMode } mutableCopy];
    if (storeIdentifier.length > 0) storeRecord[@"identifier"] = storeIdentifier;

    NSDictionary* preferenceValues = MosaicHostedAllowlistedValues(
        liveConfiguration.preferences.mosaicValues,
        @[
            @"allowsPictureInPictureMediaPlayback",
            @"fullScreenEnabled",
            @"inactiveSchedulingPolicy",
            @"tabFocusesLinks",
            @"developerExtrasEnabled",
        ]);
    NSDictionary* configurationValues = MosaicHostedAllowlistedValues(
        liveConfiguration.mosaicValues,
        @[ @"drawsBackground", @"allowsInlineMediaPlayback" ]);

    NSMutableDictionary<NSString*, id>* envelope = [@{
        @"dataStore": storeRecord,
        @"javascript": @(liveConfiguration.defaultWebpagePreferences.allowsContentJavaScript),
        @"elementFullscreenEnabled": @(liveConfiguration.preferences.elementFullscreenEnabled),
        @"preferences": preferenceValues,
        @"configurationValues": configurationValues,
    } mutableCopy];
    NSNumber* mediaTypes = objc_getAssociatedObject(liveConfiguration, &MosaicHostedMediaTypesKey);
    if (mediaTypes != nil) envelope[@"mediaTypesRequiringUserActionForPlayback"] = mediaTypes;
    NSNumber* appBound = objc_getAssociatedObject(liveConfiguration, &MosaicHostedAppBoundDomainsKey);
    if (appBound != nil) envelope[@"limitsNavigationsToAppBoundDomains"] = appBound;
    NSString* processPoolID = MosaicHostedProcessPoolIdentifier(liveConfiguration.processPool);
    if (processPoolID.length > 0) envelope[@"processPoolID"] = processPoolID;

    MosaicHostedWebViewPublish(@{
        @"op": @"webViewConfiguration",
        @"id": webView.mosaicWebViewID,
        @"configuration": envelope,
    });
    return webView;
}
@end

static void MosaicHostedExchangeConfigurationClassMethod(Class cls, SEL original, SEL replacement) {
    Method a = class_getClassMethod(cls, original);
    Method b = class_getClassMethod(cls, replacement);
    if (a != NULL && b != NULL) method_exchangeImplementations(a, b);
}

__attribute__((constructor))
static void MosaicHostedInstallCreationConfigurationContracts(void) {
    Class storeClass = NSClassFromString(@"WKWebsiteDataStore");
    if (storeClass != Nil) {
        MosaicHostedExchangeConfigurationClassMethod(
            storeClass, sel_registerName("nonPersistentDataStore"),
            @selector(mosaic_configurationNonPersistentDataStore));
        MosaicHostedExchangeConfigurationClassMethod(
            storeClass, sel_registerName("dataStoreForIdentifier:"),
            @selector(mosaic_configurationDataStoreForIdentifier:));
    }

    Class configurationClass = NSClassFromString(@"WKWebViewConfiguration");
    if (configurationClass != Nil) {
        MosaicHostedInstallExchange(
            configurationClass,
            sel_registerName("setMediaTypesRequiringUserActionForPlayback:"),
            @selector(mosaic_configurationSetMediaTypesRequiringUserActionForPlayback:));
        MosaicHostedInstallExchange(
            configurationClass,
            sel_registerName("setLimitsNavigationsToAppBoundDomains:"),
            @selector(mosaic_configurationSetLimitsNavigationsToAppBoundDomains:));
    }

    Class webViewClass = NSClassFromString(@"WKWebView");
    if (webViewClass != Nil) {
        MosaicHostedInstallExchange(
            webViewClass,
            sel_registerName("initWithFrame:configuration:"),
            @selector(mosaic_configurationInitWithFrame:configuration:));
    }
}
