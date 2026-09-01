/*
 * Mosaic — hosted WebKit modern JavaScript bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: exposes WKContentWorld, world-scoped message handlers, reply-capable
 *         JavaScript IPC and modern asynchronous JavaScript evaluation while
 *         keeping execution inside the native iPadOS WebKit process.
 * Changelog:
 * - 2026-08-31: initial content-world and reply-handler compatibility surface.
 */

static char MosaicHostedContentWorldKindKey;
static char MosaicHostedScriptMessageWorldKey;
static char MosaicHostedWorldHandlersKey;
static char MosaicHostedReplyHandlersKey;

@interface WKContentWorld : NSObject
@property(class, nonatomic, readonly) WKContentWorld* pageWorld;
@property(class, nonatomic, readonly) WKContentWorld* defaultClientWorld;
@property(nonatomic, copy, readonly) NSString* name;
+ (WKContentWorld*)worldWithName:(NSString*)name;
@end

@implementation WKContentWorld {
    NSString* _name;
}
+ (WKContentWorld*)pageWorld {
    static WKContentWorld* world;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        world = [WKContentWorld new];
        objc_setAssociatedObject(world, &MosaicHostedContentWorldKindKey, @"page",
                                 OBJC_ASSOCIATION_COPY_NONATOMIC);
    });
    return world;
}
+ (WKContentWorld*)defaultClientWorld {
    static WKContentWorld* world;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        world = [WKContentWorld new];
        objc_setAssociatedObject(world, &MosaicHostedContentWorldKindKey, @"defaultClient",
                                 OBJC_ASSOCIATION_COPY_NONATOMIC);
    });
    return world;
}
+ (WKContentWorld*)worldWithName:(NSString*)name {
    if (name.length == 0) return self.defaultClientWorld;
    static NSMutableDictionary<NSString*, WKContentWorld*>* worlds;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ worlds = [NSMutableDictionary dictionary]; });
    @synchronized (worlds) {
        WKContentWorld* world = worlds[name];
        if (world == nil) {
            world = [WKContentWorld new];
            world->_name = [name copy];
            objc_setAssociatedObject(world, &MosaicHostedContentWorldKindKey, @"named",
                                     OBJC_ASSOCIATION_COPY_NONATOMIC);
            worlds[name] = world;
        }
        return world;
    }
}
- (NSString*)name { return _name; }
@end

@interface WKScriptMessage (MosaicHostedContentWorld)
@property(nonatomic, strong) WKContentWorld* world;
@end
@implementation WKScriptMessage (MosaicHostedContentWorld)
- (WKContentWorld*)world {
    return objc_getAssociatedObject(self, &MosaicHostedScriptMessageWorldKey) ?: WKContentWorld.pageWorld;
}
- (void)setWorld:(WKContentWorld*)world {
    objc_setAssociatedObject(self, &MosaicHostedScriptMessageWorldKey, world,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
@end

static NSDictionary* MosaicHostedContentWorldDescriptor(WKContentWorld* world) {
    if (world == nil || world == WKContentWorld.pageWorld) return @{ @"kind": @"page" };
    if (world == WKContentWorld.defaultClientWorld) return @{ @"kind": @"defaultClient" };
    NSString* name = world.name;
    if (name.length > 0) return @{ @"kind": @"named", @"name": name };
    NSString* kind = objc_getAssociatedObject(world, &MosaicHostedContentWorldKindKey);
    return @{ @"kind": kind.length > 0 ? kind : @"defaultClient" };
}

static WKContentWorld* MosaicHostedContentWorldFromDescriptor(NSDictionary* descriptor) {
    NSString* kind = [descriptor[@"kind"] isKindOfClass:NSString.class] ? descriptor[@"kind"] : @"page";
    if ([kind isEqualToString:@"defaultClient"]) return WKContentWorld.defaultClientWorld;
    if ([kind isEqualToString:@"named"]) {
        NSString* name = [descriptor[@"name"] isKindOfClass:NSString.class] ? descriptor[@"name"] : @"";
        return [WKContentWorld worldWithName:name];
    }
    return WKContentWorld.pageWorld;
}

static NSString* MosaicHostedContentWorldHandlerKey(WKContentWorld* world, NSString* name) {
    NSDictionary* descriptor = MosaicHostedContentWorldDescriptor(world);
    NSString* kind = descriptor[@"kind"] ?: @"page";
    NSString* worldName = descriptor[@"name"] ?: @"";
    return [NSString stringWithFormat:@"%@:%@:%@", kind, worldName, name ?: @""];
}

static id MosaicHostedEncodeModernJavaScriptValue(id value) {
    if (value == nil || value == NSNull.null || [value isKindOfClass:NSString.class] ||
        [value isKindOfClass:NSNumber.class]) return value ?: NSNull.null;
    if ([value isKindOfClass:NSDate.class]) {
        return @{ @"__mosaicWebKitType": @"date",
                  @"value": @([(NSDate*)value timeIntervalSince1970]) };
    }
    if ([value isKindOfClass:NSArray.class]) {
        NSMutableArray* array = [NSMutableArray array];
        for (id child in (NSArray*)value) [array addObject:MosaicHostedEncodeModernJavaScriptValue(child)];
        return array;
    }
    if ([value isKindOfClass:NSDictionary.class]) {
        NSMutableDictionary* dictionary = [NSMutableDictionary dictionary];
        [(NSDictionary*)value enumerateKeysAndObjectsUsingBlock:^(id key, id child, BOOL* stop) {
            (void)stop;
            if ([key isKindOfClass:NSString.class])
                dictionary[key] = MosaicHostedEncodeModernJavaScriptValue(child);
        }];
        return dictionary;
    }
    return @{ @"__mosaicWebKitType": @"description", @"value": [value description] ?: @"" };
}

static id MosaicHostedDecodeModernJavaScriptValue(id value) {
    if ([value isKindOfClass:NSArray.class]) {
        NSMutableArray* array = [NSMutableArray array];
        for (id child in (NSArray*)value) [array addObject:MosaicHostedDecodeModernJavaScriptValue(child) ?: NSNull.null];
        return array;
    }
    if ([value isKindOfClass:NSDictionary.class]) {
        NSDictionary* dictionary = value;
        NSString* type = [dictionary[@"__mosaicWebKitType"] isKindOfClass:NSString.class]
            ? dictionary[@"__mosaicWebKitType"] : nil;
        if ([type isEqualToString:@"date"])
            return [NSDate dateWithTimeIntervalSince1970:[dictionary[@"value"] doubleValue]];
        if ([type isEqualToString:@"description"])
            return [dictionary[@"value"] isKindOfClass:NSString.class] ? dictionary[@"value"] : @"";
        NSMutableDictionary* decoded = [NSMutableDictionary dictionary];
        [dictionary enumerateKeysAndObjectsUsingBlock:^(id key, id child, BOOL* stop) {
            (void)stop;
            if ([key isKindOfClass:NSString.class])
                decoded[key] = MosaicHostedDecodeModernJavaScriptValue(child) ?: NSNull.null;
        }];
        return decoded;
    }
    return value == NSNull.null ? nil : value;
}

@interface WKUserContentController (MosaicHostedModernJavaScript)
- (void)addScriptMessageHandler:(id)handler contentWorld:(WKContentWorld*)world name:(NSString*)name;
- (void)addScriptMessageHandlerWithReply:(id)handler contentWorld:(WKContentWorld*)world name:(NSString*)name;
- (void)removeScriptMessageHandlerForName:(NSString*)name contentWorld:(WKContentWorld*)world;
- (void)removeAllScriptMessageHandlersFromContentWorld:(WKContentWorld*)world;
- (void)removeAllScriptMessageHandlers;
@end

@implementation WKUserContentController (MosaicHostedModernJavaScript)
- (NSMutableDictionary*)mosaic_worldHandlers {
    NSMutableDictionary* handlers = objc_getAssociatedObject(self, &MosaicHostedWorldHandlersKey);
    if (handlers == nil) {
        handlers = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(self, &MosaicHostedWorldHandlersKey, handlers,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return handlers;
}
- (NSMutableDictionary*)mosaic_replyHandlers {
    NSMutableDictionary* handlers = objc_getAssociatedObject(self, &MosaicHostedReplyHandlersKey);
    if (handlers == nil) {
        handlers = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(self, &MosaicHostedReplyHandlersKey, handlers,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return handlers;
}
- (void)addScriptMessageHandler:(id)handler contentWorld:(WKContentWorld*)world name:(NSString*)name {
    if (handler == nil || name.length == 0) return;
    WKContentWorld* actualWorld = world ?: WKContentWorld.pageWorld;
    NSString* key = MosaicHostedContentWorldHandlerKey(actualWorld, name);
    [self mosaic_worldHandlers][key] = handler;
    for (NSString* webViewID in self.mosaicAttachedViewIDs) {
        MosaicHostedWebViewPublish(@{
            @"op": @"addWorldScriptMessageHandler", @"id": webViewID,
            @"name": name, @"world": MosaicHostedContentWorldDescriptor(actualWorld),
        });
    }
}
- (void)addScriptMessageHandlerWithReply:(id)handler contentWorld:(WKContentWorld*)world name:(NSString*)name {
    if (handler == nil || name.length == 0) return;
    WKContentWorld* actualWorld = world ?: WKContentWorld.pageWorld;
    NSString* key = MosaicHostedContentWorldHandlerKey(actualWorld, name);
    [self mosaic_replyHandlers][key] = handler;
    for (NSString* webViewID in self.mosaicAttachedViewIDs) {
        MosaicHostedWebViewPublish(@{
            @"op": @"addReplyScriptMessageHandler", @"id": webViewID,
            @"name": name, @"world": MosaicHostedContentWorldDescriptor(actualWorld),
        });
    }
}
- (void)removeScriptMessageHandlerForName:(NSString*)name contentWorld:(WKContentWorld*)world {
    if (name.length == 0) return;
    WKContentWorld* actualWorld = world ?: WKContentWorld.pageWorld;
    NSString* key = MosaicHostedContentWorldHandlerKey(actualWorld, name);
    [[self mosaic_worldHandlers] removeObjectForKey:key];
    [[self mosaic_replyHandlers] removeObjectForKey:key];
    for (NSString* webViewID in self.mosaicAttachedViewIDs) {
        MosaicHostedWebViewPublish(@{
            @"op": @"removeWorldScriptMessageHandler", @"id": webViewID,
            @"name": name, @"world": MosaicHostedContentWorldDescriptor(actualWorld),
        });
    }
}
- (void)removeAllScriptMessageHandlersFromContentWorld:(WKContentWorld*)world {
    WKContentWorld* actualWorld = world ?: WKContentWorld.pageWorld;
    NSDictionary* descriptor = MosaicHostedContentWorldDescriptor(actualWorld);
    NSString* prefix = [NSString stringWithFormat:@"%@:%@:", descriptor[@"kind"] ?: @"page",
                        descriptor[@"name"] ?: @""];
    for (NSMutableDictionary* handlers in @[ [self mosaic_worldHandlers], [self mosaic_replyHandlers] ]) {
        NSArray* keys = [handlers.allKeys filteredArrayUsingPredicate:
            [NSPredicate predicateWithBlock:^BOOL(NSString* key, NSDictionary* bindings) {
                (void)bindings; return [key hasPrefix:prefix];
            }]];
        [handlers removeObjectsForKeys:keys];
    }
    for (NSString* webViewID in self.mosaicAttachedViewIDs) {
        MosaicHostedWebViewPublish(@{
            @"op": @"removeAllWorldScriptMessageHandlers", @"id": webViewID,
            @"world": descriptor,
        });
    }
}
- (void)removeAllScriptMessageHandlers {
    [[self mosaic_worldHandlers] removeAllObjects];
    [[self mosaic_replyHandlers] removeAllObjects];
    [self.mosaicMessageHandlers removeAllObjects];
    for (NSString* webViewID in self.mosaicAttachedViewIDs)
        MosaicHostedWebViewPublish(@{ @"op": @"removeAllScriptMessageHandlers", @"id": webViewID });
}
@end

@interface WKUserContentController (MosaicHostedModernAttach)
- (void)mosaic_modernAttachWebViewID:(NSString*)webViewID;
@end
@implementation WKUserContentController (MosaicHostedModernAttach)
- (void)mosaic_modernAttachWebViewID:(NSString*)webViewID {
    [self mosaic_modernAttachWebViewID:webViewID];
    if (webViewID.length == 0) return;
    [[self mosaic_worldHandlers] enumerateKeysAndObjectsUsingBlock:^(NSString* key, id handler, BOOL* stop) {
        (void)handler; (void)stop;
        NSArray* fields = [key componentsSeparatedByString:@":"];
        if (fields.count < 3) return;
        NSString* kind = fields[0];
        NSString* worldName = fields[1];
        NSString* name = [[fields subarrayWithRange:NSMakeRange(2, fields.count - 2)] componentsJoinedByString:@":"];
        NSMutableDictionary* world = [@{ @"kind": kind } mutableCopy];
        if ([kind isEqualToString:@"named"] && worldName.length > 0) world[@"name"] = worldName;
        MosaicHostedWebViewPublish(@{ @"op": @"addWorldScriptMessageHandler", @"id": webViewID,
                                      @"name": name, @"world": world });
    }];
    [[self mosaic_replyHandlers] enumerateKeysAndObjectsUsingBlock:^(NSString* key, id handler, BOOL* stop) {
        (void)handler; (void)stop;
        NSArray* fields = [key componentsSeparatedByString:@":"];
        if (fields.count < 3) return;
        NSString* kind = fields[0];
        NSString* worldName = fields[1];
        NSString* name = [[fields subarrayWithRange:NSMakeRange(2, fields.count - 2)] componentsJoinedByString:@":"];
        NSMutableDictionary* world = [@{ @"kind": kind } mutableCopy];
        if ([kind isEqualToString:@"named"] && worldName.length > 0) world[@"name"] = worldName;
        MosaicHostedWebViewPublish(@{ @"op": @"addReplyScriptMessageHandler", @"id": webViewID,
                                      @"name": name, @"world": world });
    }];
}
@end

@interface WKWebView (MosaicHostedModernJavaScript)
- (void)evaluateJavaScript:(NSString*)javaScriptString
                   inFrame:(WKFrameInfo*)frame
            inContentWorld:(WKContentWorld*)contentWorld
         completionHandler:(void (^)(id, NSError*))completionHandler;
- (void)callAsyncJavaScript:(NSString*)functionBody
                  arguments:(NSDictionary<NSString*, id>*)arguments
                    inFrame:(WKFrameInfo*)frame
             inContentWorld:(WKContentWorld*)contentWorld
          completionHandler:(void (^)(id, NSError*))completionHandler;
@end

@implementation WKWebView (MosaicHostedModernJavaScript)
- (void)evaluateJavaScript:(NSString*)javaScriptString
                   inFrame:(WKFrameInfo*)frame
            inContentWorld:(WKContentWorld*)contentWorld
         completionHandler:(void (^)(id, NSError*))completionHandler {
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil) self.mosaicEvaluationCallbacks[requestID] = [completionHandler copy];
    NSMutableDictionary* record = [@{
        @"op": @"evaluateJavaScriptInWorld", @"id": self.mosaicWebViewID ?: @"",
        @"request": requestID, @"script": javaScriptString ?: @"",
        @"world": MosaicHostedContentWorldDescriptor(contentWorld ?: WKContentWorld.pageWorld),
    } mutableCopy];
    if (frame != nil) record[@"frameURL"] = frame.request.URL.absoluteString ?: @"";
    MosaicHostedWebViewPublish(record);
}
- (void)callAsyncJavaScript:(NSString*)functionBody
                  arguments:(NSDictionary<NSString*, id>*)arguments
                    inFrame:(WKFrameInfo*)frame
             inContentWorld:(WKContentWorld*)contentWorld
          completionHandler:(void (^)(id, NSError*))completionHandler {
    NSString* requestID = NSUUID.UUID.UUIDString;
    if (completionHandler != nil) self.mosaicEvaluationCallbacks[requestID] = [completionHandler copy];
    NSMutableDictionary* record = [@{
        @"op": @"callAsyncJavaScript", @"id": self.mosaicWebViewID ?: @"",
        @"request": requestID, @"script": functionBody ?: @"",
        @"arguments": MosaicHostedEncodeModernJavaScriptValue(arguments ?: @{}),
        @"world": MosaicHostedContentWorldDescriptor(contentWorld ?: WKContentWorld.pageWorld),
    } mutableCopy];
    if (frame != nil) record[@"frameURL"] = frame.request.URL.absoluteString ?: @"";
    MosaicHostedWebViewPublish(record);
}
@end

static BOOL MosaicHostedHandleModernJavaScriptPayload(NSDictionary* payload) {
    NSString* kind = [payload[@"kind"] isKindOfClass:NSString.class] ? payload[@"kind"] : nil;
    if (![kind hasPrefix:@"webViewModern"] && ![kind hasPrefix:@"webViewScriptMessageWithReply"] &&
        ![kind hasPrefix:@"webViewScriptMessageInWorld"]) return NO;

    NSString* expectedKey = MosaicHostedWebViewInputKey();
    NSString* suppliedKey = [payload[@"inputKey"] isKindOfClass:NSString.class]
        ? payload[@"inputKey"] : nil;
    if (expectedKey.length == 0 || suppliedKey.length == 0 ||
        ![suppliedKey isEqualToString:expectedKey]) return YES;
    WKWebView* webView = MosaicHostedWeakWebViewLookup(payload);
    if (webView == nil) return YES;

    if ([kind isEqualToString:@"webViewModernJavaScriptResult"]) {
        NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class] ? payload[@"request"] : nil;
        void (^callback)(id, NSError*) = requestID.length > 0
            ? webView.mosaicEvaluationCallbacks[requestID] : nil;
        if (callback != nil) {
            [webView.mosaicEvaluationCallbacks removeObjectForKey:requestID];
            NSString* errorText = [payload[@"error"] isKindOfClass:NSString.class] ? payload[@"error"] : nil;
            NSError* error = errorText.length > 0
                ? [NSError errorWithDomain:@"MosaicHostedWebKit" code:12
                                  userInfo:@{NSLocalizedDescriptionKey: errorText}] : nil;
            callback(MosaicHostedDecodeModernJavaScriptValue(payload[@"value"]), error);
        }
        return YES;
    }

    NSString* name = [payload[@"name"] isKindOfClass:NSString.class] ? payload[@"name"] : @"";
    WKContentWorld* world = MosaicHostedContentWorldFromDescriptor(
        [payload[@"world"] isKindOfClass:NSDictionary.class] ? payload[@"world"] : @{});
    NSString* key = MosaicHostedContentWorldHandlerKey(world, name);
    id handler = [kind isEqualToString:@"webViewScriptMessageWithReply"]
        ? [webView.configuration.userContentController mosaic_replyHandlers][key]
        : [webView.configuration.userContentController mosaic_worldHandlers][key];
    if (handler == nil) return YES;

    WKScriptMessage* message = [WKScriptMessage new];
    message.name = name;
    message.body = MosaicHostedDecodeModernJavaScriptValue(payload[@"body"]);
    message.frameInfo = MosaicHostedFrameInfoFromUIPayload(payload, webView);
    message.webView = webView;
    message.world = world;

    if ([kind isEqualToString:@"webViewScriptMessageWithReply"]) {
        NSString* requestID = [payload[@"request"] isKindOfClass:NSString.class] ? payload[@"request"] : nil;
        void (^reply)(id, NSString*) = ^(id value, NSString* errorMessage) {
            NSMutableDictionary* record = [@{
                @"op": @"scriptMessageReply", @"id": webView.mosaicWebViewID ?: @"",
                @"request": requestID ?: @"",
                @"value": MosaicHostedEncodeModernJavaScriptValue(value),
            } mutableCopy];
            if (errorMessage.length > 0) record[@"error"] = errorMessage;
            MosaicHostedWebViewPublish(record);
        };
        SEL selector = sel_registerName("userContentController:didReceiveScriptMessage:replyHandler:");
        if ([handler respondsToSelector:selector]) {
            ((void (*)(id, SEL, id, id, id))objc_msgSend)(handler, selector,
                webView.configuration.userContentController, message, [reply copy]);
        } else {
            reply(nil, @"script message handler does not implement reply selector");
        }
        return YES;
    }

    SEL selector = sel_registerName("userContentController:didReceiveScriptMessage:");
    if ([handler respondsToSelector:selector])
        ((void (*)(id, SEL, id, id))objc_msgSend)(handler, selector,
            webView.configuration.userContentController, message);
    return YES;
}

static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload) {
    if (MosaicHostedHandleModernJavaScriptPayload(payload)) return YES;
    return MosaicHostedWebViewHandleControlPayloadUIDelegate(payload);
}

__attribute__((constructor))
static void MosaicHostedInstallModernJavaScriptContracts(void) {
    Class controllerClass = NSClassFromString(@"WKUserContentController");
    if (controllerClass != Nil) {
        MosaicHostedInstallExchange(controllerClass,
            @selector(mosaicAttachWebViewID:), @selector(mosaic_modernAttachWebViewID:));
    }
}
