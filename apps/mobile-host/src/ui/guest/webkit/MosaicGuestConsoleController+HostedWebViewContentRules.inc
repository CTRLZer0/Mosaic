/*
 * Mosaic — hosted native WebKit content-rule provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: compiles, looks up and applies WKContentRuleList objects inside the
 *         native iPadOS WebKit process. Store paths are Mosaic-owned and scoped
 *         to the active runner generation; guest paths are never trusted.
 * Changelog:
 * - 2026-08-31: initial native content-rule store and controller provider.
 */

static NSMutableDictionary<NSString*, id>* MosaicHostedContentRuleStores;
static NSMutableDictionary<NSString*, id>* MosaicHostedContentRuleLists;
static const NSUInteger MosaicHostedContentRuleSourceLimit = 16 * 1024 * 1024;

static NSMutableDictionary<NSString*, id>* MosaicHostedContentRuleStoreMap(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ MosaicHostedContentRuleStores = [NSMutableDictionary dictionary]; });
    return MosaicHostedContentRuleStores;
}
static NSMutableDictionary<NSString*, id>* MosaicHostedContentRuleListMap(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ MosaicHostedContentRuleLists = [NSMutableDictionary dictionary]; });
    return MosaicHostedContentRuleLists;
}

static BOOL MosaicHostedSafeContentRuleToken(NSString* value) {
    if (value.length == 0 || value.length > 128) return NO;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    return [[value stringByTrimmingCharactersInSet:allowed] length] == 0;
}

static NSString* MosaicHostedContentRuleStoreKey(NSString* inputKey, NSString* storeID) {
    return [NSString stringWithFormat:@"%@|%@", inputKey ?: @"", storeID ?: @"default"];
}
static NSString* MosaicHostedContentRuleListKey(NSString* inputKey, NSString* storeID,
                                                NSString* identifier) {
    return [NSString stringWithFormat:@"%@|%@|%@", inputKey ?: @"",
            storeID ?: @"default", identifier ?: @""];
}

static NSURL* MosaicHostedContentRuleRoot(NSString* inputKey) {
    NSString* appGroup = MOSAICRunnerAppGroupForInputKey(inputKey);
    NSURL* root = appGroup.length > 0
        ? [NSFileManager.defaultManager containerURLForSecurityApplicationGroupIdentifier:appGroup]
        : nil;
    if (root == nil) return nil;
    return [[[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-content-rule-stores" isDirectory:YES]
        URLByAppendingPathComponent:inputKey isDirectory:YES];
}

static id MosaicHostedNativeContentRuleStore(NSString* inputKey, NSString* storeID) {
    if (inputKey.length == 0 || !MosaicHostedSafeContentRuleToken(storeID)) return nil;
    NSString* key = MosaicHostedContentRuleStoreKey(inputKey, storeID);
    id cached = MosaicHostedContentRuleStoreMap()[key];
    if (cached != nil) return cached;
    Class storeClass = NSClassFromString(@"WKContentRuleListStore");
    if (storeClass == Nil) return nil;
    NSURL* root = MosaicHostedContentRuleRoot(inputKey);
    NSURL* directory = root != nil ? [root URLByAppendingPathComponent:storeID isDirectory:YES] : nil;
    if (directory == nil || ![NSFileManager.defaultManager createDirectoryAtURL:directory
                                               withIntermediateDirectories:YES
                                                                attributes:@{NSFilePosixPermissions: @0700}
                                                                     error:nil]) return nil;
    SEL selector = sel_registerName("storeWithURL:");
    id store = [storeClass respondsToSelector:selector]
        ? ((id (*)(id, SEL, id))objc_msgSend)(storeClass, selector, directory) : nil;
    if (store != nil) MosaicHostedContentRuleStoreMap()[key] = store;
    return store;
}

static NSString* MosaicHostedReadContentRuleSource(NSString* inputKey, NSString* relative) {
    if (inputKey.length == 0 || relative.length == 0) return nil;
    NSString* prefix = [NSString stringWithFormat:@"MosaicRunner/webview-content-rules/%@/", inputKey];
    if (![relative hasPrefix:prefix]) return nil;
    NSString* leaf = [relative substringFromIndex:prefix.length];
    if (leaf.length == 0 || [leaf containsString:@"/"] || [leaf containsString:@".."] ||
        ![leaf.pathExtension isEqualToString:@"json"]) return nil;
    NSString* appGroup = MOSAICRunnerAppGroupForInputKey(inputKey);
    NSURL* root = appGroup.length > 0
        ? [NSFileManager.defaultManager containerURLForSecurityApplicationGroupIdentifier:appGroup]
        : nil;
    if (root == nil) return nil;
    NSURL* fileURL = [[[[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-content-rules" isDirectory:YES]
        URLByAppendingPathComponent:inputKey isDirectory:YES]
        URLByAppendingPathComponent:leaf isDirectory:NO];
    NSData* data = [NSData dataWithContentsOfURL:fileURL options:NSDataReadingMappedIfSafe error:nil];
    [NSFileManager.defaultManager removeItemAtURL:fileURL error:nil];
    if (data.length == 0 || data.length > MosaicHostedContentRuleSourceLimit) return nil;
    return [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
}

static void MosaicHostedSendContentRuleStoreResult(NSString* inputKey,
                                                   NSString* requestID,
                                                   NSString* operation,
                                                   NSString* identifier,
                                                   NSArray<NSString*>* identifiers,
                                                   NSError* error) {
    if (inputKey.length == 0 || requestID.length == 0) return;
    NSMutableDictionary* event = [@{
        @"kind": @"webViewContentRuleStoreResult",
        @"inputKey": inputKey,
        @"request": requestID,
        @"operation": operation ?: @"",
    } mutableCopy];
    if (identifier.length > 0) event[@"identifier"] = identifier;
    if (identifiers != nil) event[@"identifiers"] = identifiers;
    if (error.localizedDescription.length > 0) event[@"error"] = error.localizedDescription;
    MOSAICSendGuestInputEvent(inputKey, event);
}

static BOOL MosaicHostedValidateContentRuleLease(NSString* inputKey) {
    NSUInteger slotIndex = NSNotFound;
    uint64_t generation = 0;
    return inputKey.length > 0 && MOSAICRunnerTransportKeyParse(inputKey, &slotIndex, &generation) &&
        MOSAICRunnerAppGroupForInputKey(inputKey).length > 0;
}

static void MosaicHostedHandleContentRuleStoreOperation(NSDictionary* record) {
    NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class] ? record[@"inputKey"] : nil;
    NSString* requestID = [record[@"request"] isKindOfClass:NSString.class] ? record[@"request"] : nil;
    NSString* operation = [record[@"operation"] isKindOfClass:NSString.class] ? record[@"operation"] : nil;
    NSString* storeID = [record[@"store"] isKindOfClass:NSString.class] ? record[@"store"] : @"default";
    NSString* identifier = [record[@"identifier"] isKindOfClass:NSString.class] ? record[@"identifier"] : nil;
    if (!MosaicHostedValidateContentRuleLease(inputKey) || requestID.length == 0 ||
        !MosaicHostedSafeContentRuleToken(storeID)) return;
    id store = MosaicHostedNativeContentRuleStore(inputKey, storeID);
    if (store == nil) {
        NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:81
            userInfo:@{NSLocalizedDescriptionKey: @"native content-rule store unavailable"}];
        MosaicHostedSendContentRuleStoreResult(inputKey, requestID, operation, identifier, nil, error);
        return;
    }

    if ([operation isEqualToString:@"compile"]) {
        NSString* relative = [record[@"sidecar"] isKindOfClass:NSString.class] ? record[@"sidecar"] : nil;
        NSString* source = MosaicHostedReadContentRuleSource(inputKey, relative);
        SEL selector = sel_registerName("compileContentRuleListForIdentifier:encodedContentRuleList:completionHandler:");
        if (identifier.length == 0 || source.length == 0 || ![store respondsToSelector:selector]) return;
        void (^completion)(id, NSError*) = ^(id rule, NSError* error) {
            if (rule != nil && error == nil)
                MosaicHostedContentRuleListMap()[MosaicHostedContentRuleListKey(inputKey, storeID, identifier)] = rule;
            MosaicHostedSendContentRuleStoreResult(inputKey, requestID, operation, identifier, nil, error);
        };
        ((void (*)(id, SEL, id, id, id))objc_msgSend)(store, selector, identifier, source, [completion copy]);
        return;
    }

    if ([operation isEqualToString:@"lookup"]) {
        SEL selector = sel_registerName("lookUpContentRuleListForIdentifier:completionHandler:");
        if (identifier.length == 0 || ![store respondsToSelector:selector]) return;
        void (^completion)(id, NSError*) = ^(id rule, NSError* error) {
            if (rule != nil && error == nil)
                MosaicHostedContentRuleListMap()[MosaicHostedContentRuleListKey(inputKey, storeID, identifier)] = rule;
            MosaicHostedSendContentRuleStoreResult(inputKey, requestID, operation,
                rule != nil ? identifier : nil, nil, error);
        };
        ((void (*)(id, SEL, id, id))objc_msgSend)(store, selector, identifier, [completion copy]);
        return;
    }

    if ([operation isEqualToString:@"remove"]) {
        SEL selector = sel_registerName("removeContentRuleListForIdentifier:completionHandler:");
        if (identifier.length == 0 || ![store respondsToSelector:selector]) return;
        void (^completion)(NSError*) = ^(NSError* error) {
            if (error == nil)
                [MosaicHostedContentRuleListMap() removeObjectForKey:
                    MosaicHostedContentRuleListKey(inputKey, storeID, identifier)];
            MosaicHostedSendContentRuleStoreResult(inputKey, requestID, operation, identifier, nil, error);
        };
        ((void (*)(id, SEL, id, id))objc_msgSend)(store, selector, identifier, [completion copy]);
        return;
    }

    if ([operation isEqualToString:@"list"]) {
        SEL selector = sel_registerName("getAvailableContentRuleListIdentifiers:");
        if (![store respondsToSelector:selector]) return;
        void (^completion)(NSArray*) = ^(NSArray* values) {
            NSMutableArray<NSString*>* identifiers = [NSMutableArray array];
            for (id value in values) if ([value isKindOfClass:NSString.class]) [identifiers addObject:value];
            MosaicHostedSendContentRuleStoreResult(inputKey, requestID, operation, nil, identifiers, nil);
        };
        ((void (*)(id, SEL, id))objc_msgSend)(store, selector, [completion copy]);
    }
}

static void MosaicHostedApplyContentRuleRecord(MOSAICHostedWebViewState* state,
                                               NSDictionary* record) {
    NSString* op = record[@"op"];
    if ([op isEqualToString:@"contentRuleRemoveAll"]) {
        SEL selector = sel_registerName("removeAllContentRuleLists");
        if ([state.userContentController respondsToSelector:selector])
            ((void (*)(id, SEL))objc_msgSend)(state.userContentController, selector);
        return;
    }
    NSString* storeID = [record[@"store"] isKindOfClass:NSString.class] ? record[@"store"] : @"default";
    NSString* identifier = [record[@"identifier"] isKindOfClass:NSString.class] ? record[@"identifier"] : nil;
    if (identifier.length == 0 || !MosaicHostedSafeContentRuleToken(storeID)) return;
    NSString* cacheKey = MosaicHostedContentRuleListKey(state.inputKey, storeID, identifier);
    void (^apply)(id) = ^(id rule) {
        if (rule == nil) return;
        SEL selector = [op isEqualToString:@"contentRuleRemove"]
            ? sel_registerName("removeContentRuleList:") : sel_registerName("addContentRuleList:");
        if ([state.userContentController respondsToSelector:selector])
            ((void (*)(id, SEL, id))objc_msgSend)(state.userContentController, selector, rule);
    };
    id rule = MosaicHostedContentRuleListMap()[cacheKey];
    if (rule != nil) {
        apply(rule);
        return;
    }
    id store = MosaicHostedNativeContentRuleStore(state.inputKey, storeID);
    SEL selector = sel_registerName("lookUpContentRuleListForIdentifier:completionHandler:");
    if (store == nil || ![store respondsToSelector:selector]) return;
    void (^completion)(id, NSError*) = ^(id resolved, NSError* error) {
        if (resolved != nil && error == nil) {
            MosaicHostedContentRuleListMap()[cacheKey] = resolved;
            apply(resolved);
        }
    };
    ((void (*)(id, SEL, id, id))objc_msgSend)(store, selector, identifier, [completion copy]);
}

@interface MOSAICHostedWebViewManager (MosaicHostedContentRuleProvider)
- (void)mosaic_contentRuleHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedContentRuleProvider)
- (void)mosaic_contentRuleHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    if ([op isEqualToString:@"contentRuleStore"]) {
        MosaicHostedHandleContentRuleStoreOperation(record);
        return;
    }
    if ([op isEqualToString:@"contentRuleAdd"] || [op isEqualToString:@"contentRuleRemove"] ||
        [op isEqualToString:@"contentRuleRemoveAll"]) {
        MOSAICHostedWebViewState* state = [self stateForRecord:record];
        NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class] ? record[@"inputKey"] : nil;
        if (state == nil || inputKey.length == 0 || ![inputKey isEqualToString:state.inputKey]) return;
        MosaicHostedApplyContentRuleRecord(state, record);
        return;
    }
    [self mosaic_contentRuleHandleRecord:record];
}
@end

__attribute__((constructor))
static void MosaicHostedInstallContentRuleProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass,
        @selector(mosaic_contentRuleHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
