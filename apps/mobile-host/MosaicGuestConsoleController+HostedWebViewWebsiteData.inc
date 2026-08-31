/*
 * Mosaic — hosted native WebKit website-data record provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: fetches native WKWebsiteDataRecord objects, exposes only safe record
 *         metadata to the guest and resolves later selective-removal requests
 *         through generation-bound opaque record identities.
 * Changelog:
 * - 2026-08-31: initial fetch/remove native website-data records.
 */

static char MosaicHostedWebsiteDataRecordsKey;

static NSMutableDictionary<NSString*, id>* MosaicHostedNativeWebsiteDataRecords(
    MOSAICHostedWebViewState* state) {
    NSMutableDictionary* records = objc_getAssociatedObject(state, &MosaicHostedWebsiteDataRecordsKey);
    if (records == nil) {
        records = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(state, &MosaicHostedWebsiteDataRecordsKey, records,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return records;
}

static NSSet<NSString*>* MosaicHostedWebsiteDataTypesFromRecord(NSDictionary* record) {
    NSArray* values = [record[@"types"] isKindOfClass:NSArray.class] ? record[@"types"] : @[];
    if (values.count > 0) return [NSSet setWithArray:values];
    Class dataStoreClass = NSClassFromString(@"WKWebsiteDataStore");
    SEL selector = sel_registerName("allWebsiteDataTypes");
    id all = [dataStoreClass respondsToSelector:selector]
        ? ((id (*)(id, SEL))objc_msgSend)(dataStoreClass, selector) : nil;
    return [all isKindOfClass:NSSet.class] ? all : [NSSet set];
}

@interface MOSAICHostedWebViewManager (MosaicHostedWebsiteDataProvider)
- (void)mosaic_websiteDataHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedWebsiteDataProvider)
- (void)mosaic_websiteDataHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    if (![op isEqualToString:@"dataStoreFetchRecords"] &&
        ![op isEqualToString:@"dataStoreRemoveRecords"]) {
        [self mosaic_websiteDataHandleRecord:record];
        return;
    }
    MOSAICHostedWebViewState* state = [self stateForRecord:record];
    NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class] ? record[@"inputKey"] : nil;
    NSString* requestID = [record[@"request"] isKindOfClass:NSString.class] ? record[@"request"] : nil;
    if (state == nil || inputKey.length == 0 || ![inputKey isEqualToString:state.inputKey] ||
        requestID.length == 0) return;
    id dataStore = MosaicHostedNativeDataStore(state);
    if (dataStore == nil) return;
    NSSet<NSString*>* types = MosaicHostedWebsiteDataTypesFromRecord(record);

    if ([op isEqualToString:@"dataStoreFetchRecords"]) {
        SEL selector = sel_registerName("fetchDataRecordsOfTypes:completionHandler:");
        if (![dataStore respondsToSelector:selector]) {
            MosaicHostedSendGuestEvent(state, [@{
                @"kind": @"webViewDataStoreRecords",
                @"request": requestID, @"records": @[],
            } mutableCopy]);
            return;
        }
        __weak MOSAICHostedWebViewState* weakState = state;
        void (^completion)(NSArray*) = ^(NSArray* nativeRecords) {
            MOSAICHostedWebViewState* strongState = weakState;
            if (strongState == nil) return;
            NSMutableArray* payloadRecords = [NSMutableArray array];
            NSMutableDictionary* map = MosaicHostedNativeWebsiteDataRecords(strongState);
            [map removeAllObjects];
            for (id nativeRecord in nativeRecords) {
                NSString* recordID = NSUUID.UUID.UUIDString;
                id displayName = MosaicHostedSend0(nativeRecord, "displayName");
                id dataTypes = MosaicHostedSend0(nativeRecord, "dataTypes");
                map[recordID] = nativeRecord;
                [payloadRecords addObject:@{
                    @"id": recordID,
                    @"displayName": [displayName isKindOfClass:NSString.class] ? displayName : @"",
                    @"dataTypes": [dataTypes isKindOfClass:NSSet.class]
                        ? [(NSSet*)dataTypes allObjects] : @[],
                }];
            }
            MosaicHostedSendGuestEvent(strongState, [@{
                @"kind": @"webViewDataStoreRecords",
                @"request": requestID, @"records": payloadRecords,
            } mutableCopy]);
        };
        ((void (*)(id, SEL, id, id))objc_msgSend)(dataStore, selector, types, [completion copy]);
        return;
    }

    NSArray* recordIDs = [record[@"records"] isKindOfClass:NSArray.class] ? record[@"records"] : @[];
    NSMutableArray* nativeRecords = [NSMutableArray array];
    NSMutableDictionary* map = MosaicHostedNativeWebsiteDataRecords(state);
    for (id value in recordIDs) {
        if (![value isKindOfClass:NSString.class]) continue;
        id nativeRecord = map[value];
        if (nativeRecord != nil) [nativeRecords addObject:nativeRecord];
    }
    SEL selector = sel_registerName("removeDataOfTypes:forDataRecords:completionHandler:");
    if (![dataStore respondsToSelector:selector]) {
        MosaicHostedSendGuestEvent(state, [@{
            @"kind": @"webViewDataStoreRecordsAck", @"request": requestID,
        } mutableCopy]);
        return;
    }
    __weak MOSAICHostedWebViewState* weakState = state;
    void (^completion)(void) = ^{
        MOSAICHostedWebViewState* strongState = weakState;
        if (strongState == nil) return;
        for (id value in recordIDs) {
            if ([value isKindOfClass:NSString.class])
                [MosaicHostedNativeWebsiteDataRecords(strongState) removeObjectForKey:value];
        }
        MosaicHostedSendGuestEvent(strongState, [@{
            @"kind": @"webViewDataStoreRecordsAck", @"request": requestID,
        } mutableCopy]);
    };
    ((void (*)(id, SEL, id, id, id))objc_msgSend)(
        dataStore, selector, types, nativeRecords, [completion copy]);
}
@end

__attribute__((constructor))
static void MosaicHostedInstallWebsiteDataProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass,
        @selector(mosaic_websiteDataHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
