/*
 * Mosaic — hosted native WebKit data-store mode provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: delays empty native WKWebView materialization just long enough to
 *         apply the guest's default/non-persistent/identified data-store mode
 *         to the one host WebView configuration before initialization.
 * Changelog:
 * - 2026-08-31: preserve Wry incognito and identified data-store semantics.
 */

static char MosaicHostedPendingCreatesKey;
static char MosaicHostedPendingRecordsKey;
static NSDictionary* MosaicHostedCurrentDataStoreConfiguration;
static IMP MosaicHostedOriginalNativeWebViewInit;

static NSMutableDictionary<NSString*, NSDictionary*>* MosaicHostedPendingCreates(id manager) {
    NSMutableDictionary* value = objc_getAssociatedObject(manager, &MosaicHostedPendingCreatesKey);
    if (value == nil) {
        value = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(manager, &MosaicHostedPendingCreatesKey, value,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return value;
}

static NSMutableDictionary<NSString*, NSMutableArray<NSDictionary*>*>* MosaicHostedPendingRecords(id manager) {
    NSMutableDictionary* value = objc_getAssociatedObject(manager, &MosaicHostedPendingRecordsKey);
    if (value == nil) {
        value = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(manager, &MosaicHostedPendingRecordsKey, value,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return value;
}

static id MosaicHostedNativeWebViewInit(id object, SEL selector, CGRect frame, id configuration) {
    NSDictionary* desired = MosaicHostedCurrentDataStoreConfiguration;
    if (desired != nil && configuration != nil) {
        NSString* mode = [desired[@"mode"] isKindOfClass:NSString.class]
            ? desired[@"mode"] : @"default";
        Class storeClass = NSClassFromString(@"WKWebsiteDataStore");
        id store = nil;
        if ([mode isEqualToString:@"nonPersistent"]) {
            SEL storeSelector = sel_registerName("nonPersistentDataStore");
            if ([storeClass respondsToSelector:storeSelector])
                store = ((id (*)(id, SEL))objc_msgSend)(storeClass, storeSelector);
        } else if ([mode isEqualToString:@"identifier"]) {
            NSString* text = [desired[@"identifier"] isKindOfClass:NSString.class]
                ? desired[@"identifier"] : nil;
            NSUUID* identifier = text.length > 0 ? [[NSUUID alloc] initWithUUIDString:text] : nil;
            SEL storeSelector = sel_registerName("dataStoreForIdentifier:");
            if (identifier != nil && [storeClass respondsToSelector:storeSelector])
                store = ((id (*)(id, SEL, id))objc_msgSend)(storeClass, storeSelector, identifier);
        }
        if (store != nil) {
            SEL setter = sel_registerName("setWebsiteDataStore:");
            if ([configuration respondsToSelector:setter])
                ((void (*)(id, SEL, id))objc_msgSend)(configuration, setter, store);
        }
    }
    return ((id (*)(id, SEL, CGRect, id))MosaicHostedOriginalNativeWebViewInit)(
        object, selector, frame, configuration);
}

static void MosaicHostedEnsureNativeDataStoreInitHook(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        if (!MosaicHostedLoadNativeWebKit()) return;
        Class webViewClass = NSClassFromString(@"WKWebView");
        Method method = class_getInstanceMethod(webViewClass,
            sel_registerName("initWithFrame:configuration:"));
        if (method == NULL) return;
        MosaicHostedOriginalNativeWebViewInit = method_getImplementation(method);
        method_setImplementation(method, (IMP)MosaicHostedNativeWebViewInit);
    });
}

@interface MOSAICHostedWebViewManager (MosaicHostedDataStoreModes)
- (void)mosaic_dataModeHandleRecord:(NSDictionary*)record;
- (void)mosaic_finalizePendingCreate:(NSString*)webViewID
                       configuration:(NSDictionary*)configuration;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedDataStoreModes)
- (void)mosaic_finalizePendingCreate:(NSString*)webViewID
                       configuration:(NSDictionary*)configuration {
    if (webViewID.length == 0) return;
    NSDictionary* create = MosaicHostedPendingCreates(self)[webViewID];
    if (create == nil) return;
    NSArray<NSDictionary*>* buffered = [MosaicHostedPendingRecords(self)[webViewID] copy] ?: @[];
    [MosaicHostedPendingCreates(self) removeObjectForKey:webViewID];
    [MosaicHostedPendingRecords(self) removeObjectForKey:webViewID];

    MosaicHostedEnsureNativeDataStoreInitHook();
    MosaicHostedCurrentDataStoreConfiguration = configuration ?: @{ @"mode": @"default" };
    [self mosaic_dataModeHandleRecord:create];
    MosaicHostedCurrentDataStoreConfiguration = nil;

    for (NSDictionary* pending in buffered) {
        [self mosaic_dataModeHandleRecord:pending];
    }
}

- (void)mosaic_dataModeHandleRecord:(NSDictionary*)record {
    if (![record isKindOfClass:NSDictionary.class]) return;
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    NSString* webViewID = [record[@"id"] isKindOfClass:NSString.class] ? record[@"id"] : nil;

    if ([op isEqualToString:@"create"] && webViewID.length > 0) {
        MosaicHostedPendingCreates(self)[webViewID] = [record copy];
        MosaicHostedPendingRecords(self)[webViewID] = [NSMutableArray array];
        __weak MOSAICHostedWebViewManager* weakSelf = self;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(25 * NSEC_PER_MSEC)),
                       dispatch_get_main_queue(), ^{
            MOSAICHostedWebViewManager* strongSelf = weakSelf;
            if (strongSelf != nil && MosaicHostedPendingCreates(strongSelf)[webViewID] != nil) {
                [strongSelf mosaic_finalizePendingCreate:webViewID
                                           configuration:@{ @"mode": @"default" }];
            }
        });
        return;
    }

    if (webViewID.length > 0 && MosaicHostedPendingCreates(self)[webViewID] != nil) {
        if ([op isEqualToString:@"dataStoreConfiguration"]) {
            NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class]
                ? record[@"inputKey"] : nil;
            NSString* createKey = [MosaicHostedPendingCreates(self)[webViewID][@"inputKey"]
                isKindOfClass:NSString.class]
                ? MosaicHostedPendingCreates(self)[webViewID][@"inputKey"] : nil;
            if (inputKey.length == 0 || ![inputKey isEqualToString:createKey]) return;
            NSMutableDictionary* configuration = [@{
                @"mode": [record[@"mode"] isKindOfClass:NSString.class]
                    ? record[@"mode"] : @"default",
            } mutableCopy];
            NSString* identifier = [record[@"identifier"] isKindOfClass:NSString.class]
                ? record[@"identifier"] : nil;
            if (identifier.length > 0) configuration[@"identifier"] = identifier;
            [self mosaic_finalizePendingCreate:webViewID configuration:configuration];
            return;
        }
        if ([op isEqualToString:@"destroy"]) {
            [MosaicHostedPendingCreates(self) removeObjectForKey:webViewID];
            [MosaicHostedPendingRecords(self) removeObjectForKey:webViewID];
            return;
        }
        [MosaicHostedPendingRecords(self)[webViewID] addObject:[record copy]];
        return;
    }

    // Late configuration records are harmless: an older guest may race the
    // bounded default fallback, but we never recreate a live WebView just to
    // change storage identity underneath it.
    if ([op isEqualToString:@"dataStoreConfiguration"]) return;
    [self mosaic_dataModeHandleRecord:record];
}
@end

__attribute__((constructor))
static void MosaicHostedInstallDataStoreModeProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass, @selector(mosaic_dataModeHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
