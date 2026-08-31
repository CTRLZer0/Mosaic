/*
 * Mosaic — hosted WebKit data-store mode bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: preserves Wry's default/non-persistent/identified data-store choice
 *         as configuration metadata for the single native host WKWebView.
 * Changelog:
 * - 2026-08-31: forward incognito and identified WKWebsiteDataStore modes.
 */

static char MosaicHostedDataStoreModeKey;
static char MosaicHostedDataStoreIdentifierKey;

@interface WKWebsiteDataStore (MosaicHostedModeMetadata)
+ (instancetype)mosaic_nonPersistentDataStore;
+ (instancetype)mosaic_dataStoreForIdentifier:(NSUUID*)identifier;
@end

@implementation WKWebsiteDataStore (MosaicHostedModeMetadata)
+ (instancetype)mosaic_nonPersistentDataStore {
    WKWebsiteDataStore* store = [self mosaic_nonPersistentDataStore];
    objc_setAssociatedObject(store, &MosaicHostedDataStoreModeKey, @"nonPersistent",
                             OBJC_ASSOCIATION_COPY_NONATOMIC);
    return store;
}

+ (instancetype)mosaic_dataStoreForIdentifier:(NSUUID*)identifier {
    WKWebsiteDataStore* store = [self mosaic_dataStoreForIdentifier:identifier];
    objc_setAssociatedObject(store, &MosaicHostedDataStoreModeKey, @"identifier",
                             OBJC_ASSOCIATION_COPY_NONATOMIC);
    if (identifier != nil) {
        objc_setAssociatedObject(store, &MosaicHostedDataStoreIdentifierKey,
                                 identifier.UUIDString, OBJC_ASSOCIATION_COPY_NONATOMIC);
    }
    return store;
}
@end

@interface WKWebView (MosaicHostedModeForwarding)
- (instancetype)mosaic_modeInitWithFrame:(CGRect)frame configuration:(WKWebViewConfiguration*)configuration;
@end

@implementation WKWebView (MosaicHostedModeForwarding)
- (instancetype)mosaic_modeInitWithFrame:(CGRect)frame configuration:(WKWebViewConfiguration*)configuration {
    WKWebView* webView = [self mosaic_modeInitWithFrame:frame configuration:configuration];
    if (webView.mosaicWebViewID.length == 0) return webView;
    WKWebsiteDataStore* store = webView.configuration.websiteDataStore;
    NSString* mode = objc_getAssociatedObject(store, &MosaicHostedDataStoreModeKey) ?: @"default";
    NSString* identifier = objc_getAssociatedObject(store, &MosaicHostedDataStoreIdentifierKey);
    NSMutableDictionary* record = [@{
        @"op": @"dataStoreConfiguration",
        @"id": webView.mosaicWebViewID,
        @"mode": mode,
    } mutableCopy];
    if (identifier.length > 0) record[@"identifier"] = identifier;
    MosaicHostedWebViewPublish(record);
    return webView;
}
@end

static void MosaicHostedExchangeClassMethod(Class cls, SEL original, SEL replacement) {
    Class meta = object_getClass(cls);
    Method a = class_getClassMethod(cls, original);
    Method b = class_getClassMethod(cls, replacement);
    if (meta != Nil && a != NULL && b != NULL) method_exchangeImplementations(a, b);
}

__attribute__((constructor))
static void MosaicHostedInstallDataStoreModeContracts(void) {
    Class storeClass = NSClassFromString(@"WKWebsiteDataStore");
    if (storeClass != Nil) {
        MosaicHostedExchangeClassMethod(storeClass,
            sel_registerName("nonPersistentDataStore"),
            @selector(mosaic_nonPersistentDataStore));
        MosaicHostedExchangeClassMethod(storeClass,
            sel_registerName("dataStoreForIdentifier:"),
            @selector(mosaic_dataStoreForIdentifier:));
    }
    Class webViewClass = NSClassFromString(@"WKWebView");
    if (webViewClass != Nil) {
        MosaicHostedInstallExchange(webViewClass,
            sel_registerName("initWithFrame:configuration:"),
            @selector(mosaic_modeInitWithFrame:configuration:));
    }
}
