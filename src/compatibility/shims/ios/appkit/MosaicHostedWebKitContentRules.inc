/*
 * Mosaic — hosted WebKit content-rule bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: exposes WKContentRuleListStore and WKContentRuleList while delegating
 *         compilation/storage/filtering to native iPadOS WebKit. Large rule
 *         JSON uses generation-scoped sidecars rather than stdout JSON.
 * Changelog:
 * - 2026-08-31: initial compile/lookup/remove/list/apply content-rule support.
 */

static NSMutableDictionary<NSString*, NSDictionary*>* MosaicHostedContentRuleCallbacks;
static char MosaicHostedContentRulesKey;

static NSMutableDictionary<NSString*, NSDictionary*>* MosaicHostedContentRuleCallbackMap(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ MosaicHostedContentRuleCallbacks = [NSMutableDictionary dictionary]; });
    return MosaicHostedContentRuleCallbacks;
}

static NSString* MosaicHostedStableStoreID(NSURL* url) {
    const char* bytes = url.path.UTF8String ?: "";
    uint64_t hash = 1469598103934665603ULL;
    for (const unsigned char* cursor = (const unsigned char*)bytes; *cursor != 0; ++cursor) {
        hash ^= (uint64_t)*cursor;
        hash *= 1099511628211ULL;
    }
    return [NSString stringWithFormat:@"custom-%016llx", (unsigned long long)hash];
}

static NSString* MosaicHostedWriteContentRuleSidecar(NSString* source) {
    NSData* data = [source dataUsingEncoding:NSUTF8StringEncoding];
    NSString* inputKey = MosaicHostedSafeToken(MosaicHostedWebViewInputKey());
    NSURL* root = MosaicRunnerContainerURL();
    if (data.length == 0 || inputKey.length == 0 || root == nil) return nil;
    NSURL* directory = [[[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-content-rules" isDirectory:YES]
        URLByAppendingPathComponent:inputKey isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES
                                                 attributes:@{NSFilePosixPermissions: @0700}
                                                      error:nil]) return nil;
    NSString* leaf = [NSUUID.UUID.UUIDString stringByAppendingPathExtension:@"json"];
    NSURL* fileURL = [directory URLByAppendingPathComponent:leaf isDirectory:NO];
    if (![data writeToURL:fileURL options:NSDataWritingAtomic error:nil]) return nil;
    return [NSString stringWithFormat:@"MosaicRunner/webview-content-rules/%@/%@", inputKey, leaf];
}

@interface WKContentRuleList : NSObject
@property(nonatomic, copy) NSString* identifier;
@property(nonatomic, copy) NSString* mosaicStoreID;
@end
@implementation WKContentRuleList
@end

@interface WKContentRuleListStore : NSObject
@property(nonatomic, copy) NSString* mosaicStoreID;
+ (instancetype)defaultStore;
+ (instancetype)storeWithURL:(NSURL*)url;
- (void)compileContentRuleListForIdentifier:(NSString*)identifier
                     encodedContentRuleList:(NSString*)encodedContentRuleList
                          completionHandler:(void (^)(WKContentRuleList*, NSError*))completionHandler;
- (void)lookUpContentRuleListForIdentifier:(NSString*)identifier
                         completionHandler:(void (^)(WKContentRuleList*, NSError*))completionHandler;
- (void)removeContentRuleListForIdentifier:(NSString*)identifier
                         completionHandler:(void (^)(NSError*))completionHandler;
- (void)getAvailableContentRuleListIdentifiers:(void (^)(NSArray<NSString*>*))completionHandler;
@end

@implementation WKContentRuleListStore
+ (instancetype)defaultStore {
    static WKContentRuleListStore* store;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        store = [WKContentRuleListStore new];
        store.mosaicStoreID = @"default";
    });
    return store;
}
+ (instancetype)storeWithURL:(NSURL*)url {
    WKContentRuleListStore* store = [WKContentRuleListStore new];
    store.mosaicStoreID = MosaicHostedStableStoreID(url);
    return store;
}
- (instancetype)init {
    self = [super init];
    if (self) _mosaicStoreID = @"default";
    return self;
}
- (void)mosaic_sendOperation:(NSString*)operation
                  identifier:(NSString*)identifier
                     sidecar:(NSString*)sidecar
                  completion:(id)completion {
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completion != nil) {
        @synchronized (MosaicHostedContentRuleCallbackMap()) {
            MosaicHostedContentRuleCallbackMap()[requestID] = @{
                @"operation": operation ?: @"",
                @"store": self.mosaicStoreID ?: @"default",
                @"block": [completion copy],
            };
        }
    }
    NSMutableDictionary* record = [@{
        @"op": @"contentRuleStore",
        @"request": requestID,
        @"operation": operation ?: @"",
        @"store": self.mosaicStoreID ?: @"default",
    } mutableCopy];
    if (identifier.length > 0) record[@"identifier"] = identifier;
    if (sidecar.length > 0) record[@"sidecar"] = sidecar;
    MosaicHostedWebViewPublish(record);
}
- (void)compileContentRuleListForIdentifier:(NSString*)identifier
                     encodedContentRuleList:(NSString*)encodedContentRuleList
                          completionHandler:(void (^)(WKContentRuleList*, NSError*))completionHandler {
    NSString* sidecar = MosaicHostedWriteContentRuleSidecar(encodedContentRuleList ?: @"");
    if (identifier.length == 0 || sidecar.length == 0) {
        if (completionHandler) completionHandler(nil,
            [NSError errorWithDomain:@"MosaicHostedWebKit" code:71
                            userInfo:@{NSLocalizedDescriptionKey: @"unable to stage content-rule source"}]);
        return;
    }
    [self mosaic_sendOperation:@"compile" identifier:identifier sidecar:sidecar completion:completionHandler];
}
- (void)lookUpContentRuleListForIdentifier:(NSString*)identifier
                         completionHandler:(void (^)(WKContentRuleList*, NSError*))completionHandler {
    [self mosaic_sendOperation:@"lookup" identifier:identifier sidecar:nil completion:completionHandler];
}
- (void)removeContentRuleListForIdentifier:(NSString*)identifier
                         completionHandler:(void (^)(NSError*))completionHandler {
    [self mosaic_sendOperation:@"remove" identifier:identifier sidecar:nil completion:completionHandler];
}
- (void)getAvailableContentRuleListIdentifiers:(void (^)(NSArray<NSString*>*))completionHandler {
    [self mosaic_sendOperation:@"list" identifier:nil sidecar:nil completion:completionHandler];
}
@end

static NSMutableArray<WKContentRuleList*>* MosaicHostedControllerContentRules(
    WKUserContentController* controller) {
    NSMutableArray* rules = objc_getAssociatedObject(controller, &MosaicHostedContentRulesKey);
    if (rules == nil) {
        rules = [NSMutableArray array];
        objc_setAssociatedObject(controller, &MosaicHostedContentRulesKey, rules,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return rules;
}

static void MosaicHostedPublishContentRuleForWebView(NSString* op, NSString* webViewID,
                                                      WKContentRuleList* rule) {
    if (webViewID.length == 0 || rule.identifier.length == 0) return;
    MosaicHostedWebViewPublish(@{
        @"op": op,
        @"id": webViewID,
        @"store": rule.mosaicStoreID ?: @"default",
        @"identifier": rule.identifier,
    });
}

@implementation WKUserContentController (MosaicHostedContentRules)
- (void)addContentRuleList:(WKContentRuleList*)ruleList {
    if (ruleList == nil || ruleList.identifier.length == 0) return;
    NSMutableArray* rules = MosaicHostedControllerContentRules(self);
    NSIndexSet* existing = [rules indexesOfObjectsPassingTest:^BOOL(WKContentRuleList* rule,
                                                                     NSUInteger index, BOOL* stop) {
        (void)index; (void)stop;
        return [rule.identifier isEqualToString:ruleList.identifier] &&
            [rule.mosaicStoreID isEqualToString:ruleList.mosaicStoreID];
    }];
    [rules removeObjectsAtIndexes:existing];
    [rules addObject:ruleList];
    for (NSString* webViewID in self.mosaicAttachedViewIDs)
        MosaicHostedPublishContentRuleForWebView(@"contentRuleAdd", webViewID, ruleList);
}
- (void)removeContentRuleList:(WKContentRuleList*)ruleList {
    if (ruleList == nil) return;
    [MosaicHostedControllerContentRules(self) removeObject:ruleList];
    for (NSString* webViewID in self.mosaicAttachedViewIDs)
        MosaicHostedPublishContentRuleForWebView(@"contentRuleRemove", webViewID, ruleList);
}
- (void)removeAllContentRuleLists {
    [MosaicHostedControllerContentRules(self) removeAllObjects];
    for (NSString* webViewID in self.mosaicAttachedViewIDs)
        MosaicHostedWebViewPublish(@{ @"op": @"contentRuleRemoveAll", @"id": webViewID });
}
@end

static void MosaicHostedReplayContentRulesForWebView(WKWebView* webView) {
    if (webView.mosaicWebViewID.length == 0) return;
    for (WKContentRuleList* rule in MosaicHostedControllerContentRules(
             webView.configuration.userContentController)) {
        MosaicHostedPublishContentRuleForWebView(@"contentRuleAdd", webView.mosaicWebViewID, rule);
    }
}

static BOOL MosaicHostedHandleContentRulePayload(NSDictionary* payload) {
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    if (![kind isEqualToString:@"webViewContentRuleStoreResult"]) return NO;
    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : nil;
    if (expectedKey.length == 0 || suppliedKey.length == 0 ||
        ![suppliedKey isEqualToString:expectedKey]) return YES;
    NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class]
        ? payload[@"request"] : nil;
    NSDictionary* callback = nil;
    @synchronized (MosaicHostedContentRuleCallbackMap()) {
        callback = requestID.length > 0 ? MosaicHostedContentRuleCallbackMap()[requestID] : nil;
        if (requestID.length > 0) [MosaicHostedContentRuleCallbackMap() removeObjectForKey:requestID];
    }
    if (callback == nil) return YES;
    NSString* operation = callback[@"operation"];
    NSString* errorText = [payload[@"error"] isKindOfClass:NSString.class] ? payload[@"error"] : nil;
    NSError* error = errorText.length > 0
        ? [NSError errorWithDomain:@"MosaicHostedWebKit" code:72
                          userInfo:@{NSLocalizedDescriptionKey: errorText}] : nil;
    if ([operation isEqualToString:@"list"]) {
        void (^block)(NSArray<NSString*>*) = callback[@"block"];
        NSArray* identifiers = [payload[@"identifiers"] isKindOfClass:NSArray.class]
            ? payload[@"identifiers"] : @[];
        if (block) block(identifiers);
        return YES;
    }
    if ([operation isEqualToString:@"remove"]) {
        void (^block)(NSError*) = callback[@"block"];
        if (block) block(error);
        return YES;
    }
    void (^block)(WKContentRuleList*, NSError*) = callback[@"block"];
    WKContentRuleList* rule = nil;
    NSString* identifier = [payload[@"identifier"] isKindOfClass:NSString.class]
        ? payload[@"identifier"] : nil;
    if (error == nil && identifier.length > 0) {
        rule = [WKContentRuleList new];
        rule.identifier = identifier;
        rule.mosaicStoreID = callback[@"store"] ?: @"default";
    }
    if (block) block(rule, error);
    return YES;
}

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (MosaicHostedHandleContentRulePayload(payload)) return YES;
    return MosaicHostedWebViewHandleControlPayloadFind(payload);
}
