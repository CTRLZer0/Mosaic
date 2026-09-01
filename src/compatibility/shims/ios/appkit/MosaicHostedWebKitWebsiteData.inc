/*
 * Mosaic — hosted WebKit website-data record bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: exposes WKWebsiteDataRecord metadata and selective removal while
 *         retaining the real record objects exclusively in native iPadOS WebKit.
 * Changelog:
 * - 2026-08-31: add fetch/remove website-data-record contracts.
 */

static char MosaicHostedWebsiteDataRecordIDKey;
static char MosaicHostedWebsiteDataCallbacksKey;

@interface WKWebsiteDataRecord : NSObject
@property(nonatomic, copy) NSString* displayName;
@property(nonatomic, copy) NSSet<NSString*>* dataTypes;
@end
@implementation WKWebsiteDataRecord
@end

static NSString* MosaicHostedWebsiteDataRecordID(WKWebsiteDataRecord* record) {
    return objc_getAssociatedObject(record, &MosaicHostedWebsiteDataRecordIDKey);
}
static void MosaicHostedSetWebsiteDataRecordID(WKWebsiteDataRecord* record, NSString* recordID) {
    objc_setAssociatedObject(record, &MosaicHostedWebsiteDataRecordIDKey, [recordID copy],
                             OBJC_ASSOCIATION_COPY_NONATOMIC);
}

static NSMutableDictionary<NSString*, NSDictionary*>*
MosaicHostedWebsiteDataCallbacks(WKWebsiteDataStore* store) {
    NSMutableDictionary* callbacks = objc_getAssociatedObject(store,
        &MosaicHostedWebsiteDataCallbacksKey);
    if (callbacks == nil) {
        callbacks = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(store, &MosaicHostedWebsiteDataCallbacksKey, callbacks,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return callbacks;
}

@interface WKWebsiteDataStore (MosaicHostedWebsiteDataDeclarations)
- (NSString*)mosaic_dataStoreWebViewID;
@end

@implementation WKWebsiteDataStore (MosaicHostedWebsiteDataRecords)
- (void)fetchDataRecordsOfTypes:(NSSet<NSString*>*)dataTypes
              completionHandler:(void (^)(NSArray<WKWebsiteDataRecord*>*))completionHandler {
    NSString* webViewID = [self mosaic_dataStoreWebViewID];
    if (webViewID.length == 0) {
        if (completionHandler) completionHandler(@[]);
        return;
    }
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil) {
        MosaicHostedWebsiteDataCallbacks(self)[requestID] = @{
            @"kind": @"fetch", @"block": [completionHandler copy],
        };
    }
    MosaicHostedWebViewPublish(@{
        @"op": @"dataStoreFetchRecords", @"id": webViewID, @"request": requestID,
        @"types": dataTypes.allObjects ?: @[],
    });
}
- (void)removeDataOfTypes:(NSSet<NSString*>*)dataTypes
           forDataRecords:(NSArray<WKWebsiteDataRecord*>*)dataRecords
        completionHandler:(void (^)(void))completionHandler {
    NSString* webViewID = [self mosaic_dataStoreWebViewID];
    if (webViewID.length == 0) {
        if (completionHandler) completionHandler();
        return;
    }
    NSMutableArray<NSString*>* recordIDs = [NSMutableArray array];
    for (id candidate in dataRecords) {
        if (![candidate isKindOfClass:WKWebsiteDataRecord.class]) continue;
        NSString* recordID = MosaicHostedWebsiteDataRecordID(candidate);
        if (recordID.length > 0) [recordIDs addObject:recordID];
    }
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil) {
        MosaicHostedWebsiteDataCallbacks(self)[requestID] = @{
            @"kind": @"remove", @"block": [completionHandler copy],
        };
    }
    MosaicHostedWebViewPublish(@{
        @"op": @"dataStoreRemoveRecords", @"id": webViewID, @"request": requestID,
        @"types": dataTypes.allObjects ?: @[], @"records": recordIDs,
    });
}
@end

static BOOL MosaicHostedHandleWebsiteDataPayload(NSDictionary* payload) {
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    if (![kind isEqualToString:@"webViewDataStoreRecords"] &&
        ![kind isEqualToString:@"webViewDataStoreRecordsAck"]) return NO;
    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : nil;
    if (expectedKey.length == 0 || suppliedKey.length == 0 ||
        ![suppliedKey isEqualToString:expectedKey]) return YES;
    WKWebView* webView = MosaicHostedWeakWebViewLookup(payload);
    NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class]
        ? payload[@"request"] : nil;
    if (webView == nil || requestID.length == 0) return YES;
    WKWebsiteDataStore* store = webView.configuration.websiteDataStore;
    NSDictionary* callback = MosaicHostedWebsiteDataCallbacks(store)[requestID];
    if (callback == nil) return YES;
    [MosaicHostedWebsiteDataCallbacks(store) removeObjectForKey:requestID];
    if ([callback[@"kind"] isEqualToString:@"remove"]) {
        void (^block)(void) = callback[@"block"];
        if (block) block();
        return YES;
    }
    NSMutableArray<WKWebsiteDataRecord*>* records = [NSMutableArray array];
    NSArray* payloadRecords = [payload[@"records"] isKindOfClass:NSArray.class]
        ? payload[@"records"] : @[];
    for (id item in payloadRecords) {
        if (![item isKindOfClass:NSDictionary.class]) continue;
        NSString* recordID = [item[@"id"] isKindOfClass:NSString.class] ? item[@"id"] : nil;
        if (recordID.length == 0) continue;
        WKWebsiteDataRecord* record = [WKWebsiteDataRecord new];
        record.displayName = [item[@"displayName"] isKindOfClass:NSString.class]
            ? item[@"displayName"] : @"";
        NSArray* types = [item[@"dataTypes"] isKindOfClass:NSArray.class] ? item[@"dataTypes"] : @[];
        record.dataTypes = [NSSet setWithArray:types];
        MosaicHostedSetWebsiteDataRecordID(record, recordID);
        [records addObject:record];
    }
    void (^block)(NSArray*) = callback[@"block"];
    if (block) block(records);
    return YES;
}

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (MosaicHostedHandleWebsiteDataPayload(payload)) return YES;
    return MosaicHostedWebViewHandleControlPayloadCookieAdvanced(payload);
}
