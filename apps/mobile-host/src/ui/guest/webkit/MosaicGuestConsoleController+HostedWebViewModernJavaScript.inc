/*
 * Mosaic — hosted native WebKit modern JavaScript provider
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: maps WKContentWorld, reply-capable script messages and modern async
 *         JavaScript calls onto the real native iPadOS WKWebView.
 * Changelog:
 * - 2026-08-31: initial content-world/reply/async-JavaScript provider.
 */

static char MosaicHostedModernHandlersKey;
static char MosaicHostedModernReplyHandlersKey;
static char MosaicHostedModernPendingRepliesKey;
static const NSTimeInterval MosaicHostedModernReplyTimeout = 15.0;

static id MosaicHostedNativeContentWorld(NSDictionary* descriptor) {
    Class worldClass = NSClassFromString(@"WKContentWorld");
    if (worldClass == Nil) return nil;
    NSString* kind = [descriptor[@"kind"] isKindOfClass:NSString.class]
        ? descriptor[@"kind"] : @"page";
    if ([kind isEqualToString:@"defaultClient"]) {
        SEL selector = sel_registerName("defaultClientWorld");
        return [worldClass respondsToSelector:selector]
            ? ((id (*)(id, SEL))objc_msgSend)(worldClass, selector) : nil;
    }
    if ([kind isEqualToString:@"named"]) {
        NSString* name = [descriptor[@"name"] isKindOfClass:NSString.class]
            ? descriptor[@"name"] : nil;
        SEL selector = sel_registerName("worldWithName:");
        return name.length > 0 && [worldClass respondsToSelector:selector]
            ? ((id (*)(id, SEL, id))objc_msgSend)(worldClass, selector, name) : nil;
    }
    SEL selector = sel_registerName("pageWorld");
    return [worldClass respondsToSelector:selector]
        ? ((id (*)(id, SEL))objc_msgSend)(worldClass, selector) : nil;
}

static NSString* MosaicHostedNativeWorldKey(NSDictionary* descriptor, NSString* name) {
    NSString* kind = [descriptor[@"kind"] isKindOfClass:NSString.class]
        ? descriptor[@"kind"] : @"page";
    NSString* worldName = [descriptor[@"name"] isKindOfClass:NSString.class]
        ? descriptor[@"name"] : @"";
    return [NSString stringWithFormat:@"%@:%@:%@", kind, worldName, name ?: @""];
}

static id MosaicHostedNativeEncodeJavaScriptValue(id value) {
    if (value == nil || value == NSNull.null || [value isKindOfClass:NSString.class] ||
        [value isKindOfClass:NSNumber.class]) return value ?: NSNull.null;
    if ([value isKindOfClass:NSDate.class]) {
        return @{ @"__mosaicWebKitType": @"date",
                  @"value": @([(NSDate*)value timeIntervalSince1970]) };
    }
    if ([value isKindOfClass:NSArray.class]) {
        NSMutableArray* array = [NSMutableArray array];
        for (id child in (NSArray*)value)
            [array addObject:MosaicHostedNativeEncodeJavaScriptValue(child) ?: NSNull.null];
        return array;
    }
    if ([value isKindOfClass:NSDictionary.class]) {
        NSMutableDictionary* dictionary = [NSMutableDictionary dictionary];
        [(NSDictionary*)value enumerateKeysAndObjectsUsingBlock:^(id key, id child, BOOL* stop) {
            (void)stop;
            if ([key isKindOfClass:NSString.class])
                dictionary[key] = MosaicHostedNativeEncodeJavaScriptValue(child) ?: NSNull.null;
        }];
        return dictionary;
    }
    return @{ @"__mosaicWebKitType": @"description", @"value": [value description] ?: @"" };
}

static id MosaicHostedNativeDecodeJavaScriptValue(id value) {
    if ([value isKindOfClass:NSArray.class]) {
        NSMutableArray* array = [NSMutableArray array];
        for (id child in (NSArray*)value)
            [array addObject:MosaicHostedNativeDecodeJavaScriptValue(child) ?: NSNull.null];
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
                decoded[key] = MosaicHostedNativeDecodeJavaScriptValue(child) ?: NSNull.null;
        }];
        return decoded;
    }
    return value == NSNull.null ? nil : value;
}

static NSMutableDictionary* MosaicHostedModernHandlers(MOSAICHostedWebViewState* state) {
    NSMutableDictionary* handlers = objc_getAssociatedObject(state, &MosaicHostedModernHandlersKey);
    if (handlers == nil) {
        handlers = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(state, &MosaicHostedModernHandlersKey, handlers,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return handlers;
}
static NSMutableDictionary* MosaicHostedModernReplyHandlers(MOSAICHostedWebViewState* state) {
    NSMutableDictionary* handlers = objc_getAssociatedObject(state, &MosaicHostedModernReplyHandlersKey);
    if (handlers == nil) {
        handlers = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(state, &MosaicHostedModernReplyHandlersKey, handlers,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return handlers;
}
static NSMutableDictionary* MosaicHostedModernPendingReplies(MOSAICHostedWebViewState* state) {
    NSMutableDictionary* replies = objc_getAssociatedObject(state, &MosaicHostedModernPendingRepliesKey);
    if (replies == nil) {
        replies = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(state, &MosaicHostedModernPendingRepliesKey, replies,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return replies;
}

@class MOSAICHostedModernMessageHandler;
@class MOSAICHostedModernReplyMessageHandler;

@interface MOSAICHostedModernMessageHandler : NSObject
@property(nonatomic, weak) MOSAICHostedWebViewState* state;
@property(nonatomic, copy) NSString* name;
@property(nonatomic, copy) NSDictionary* world;
@end

@interface MOSAICHostedModernReplyMessageHandler : NSObject
@property(nonatomic, weak) MOSAICHostedWebViewState* state;
@property(nonatomic, copy) NSString* name;
@property(nonatomic, copy) NSDictionary* world;
@end

static NSMutableDictionary* MosaicHostedModernMessageEvent(id message,
                                                            MOSAICHostedWebViewState* state,
                                                            NSString* name,
                                                            NSDictionary* world,
                                                            NSString* kind) {
    id body = MosaicHostedSend0(message, "body");
    id frameInfo = MosaicHostedSend0(message, "frameInfo");
    NSURLRequest* request = MosaicHostedSend0(frameInfo, "request");
    NSMutableDictionary* event = [@{
        @"kind": kind,
        @"name": name ?: @"",
        @"world": world ?: @{ @"kind": @"page" },
        @"body": MosaicHostedNativeEncodeJavaScriptValue(body),
    } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedRequestPayload(request)];
    return event;
}

@implementation MOSAICHostedModernMessageHandler
- (void)userContentController:(id)controller didReceiveScriptMessage:(id)message {
    (void)controller;
    MosaicHostedSendGuestEvent(self.state,
        MosaicHostedModernMessageEvent(message, self.state, self.name, self.world,
                                       @"webViewScriptMessageInWorld"));
}
@end

@implementation MOSAICHostedModernReplyMessageHandler
- (void)userContentController:(id)controller
      didReceiveScriptMessage:(id)message
                 replyHandler:(void (^)(id, NSString*))replyHandler {
    (void)controller;
    MOSAICHostedWebViewState* state = self.state;
    if (state == nil || replyHandler == nil) {
        if (replyHandler) replyHandler(nil, @"Mosaic WebKit guest is unavailable");
        return;
    }
    NSString* requestID = NSUUID.UUID.UUIDString;
    MosaicHostedModernPendingReplies(state)[requestID] = [replyHandler copy];
    NSMutableDictionary* event = MosaicHostedModernMessageEvent(
        message, state, self.name, self.world, @"webViewScriptMessageWithReply");
    event[@"request"] = requestID;
    if (!MosaicHostedSendGuestEvent(state, event)) {
        [MosaicHostedModernPendingReplies(state) removeObjectForKey:requestID];
        replyHandler(nil, @"Mosaic WebKit control lane unavailable");
        return;
    }
    __weak MOSAICHostedWebViewState* weakState = state;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                 (int64_t)(MosaicHostedModernReplyTimeout * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        MOSAICHostedWebViewState* strongState = weakState;
        void (^pending)(id, NSString*) = requestID.length > 0
            ? MosaicHostedModernPendingReplies(strongState)[requestID] : nil;
        if (pending == nil) return;
        [MosaicHostedModernPendingReplies(strongState) removeObjectForKey:requestID];
        pending(nil, @"Mosaic WebKit script reply timed out");
    });
}
@end

static void MosaicHostedSendModernJavaScriptResult(MOSAICHostedWebViewState* state,
                                                    NSString* requestID,
                                                    id value,
                                                    NSError* error) {
    NSMutableDictionary* event = [@{
        @"kind": @"webViewModernJavaScriptResult",
        @"request": requestID ?: @"",
        @"value": MosaicHostedNativeEncodeJavaScriptValue(value),
    } mutableCopy];
    if (error.localizedDescription.length > 0) event[@"error"] = error.localizedDescription;
    MosaicHostedSendGuestEvent(state, event);
}

@interface MOSAICHostedWebViewManager (MosaicHostedModernJavaScriptProvider)
- (void)mosaic_modernJavaScriptHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedModernJavaScriptProvider)
- (void)mosaic_modernJavaScriptHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    BOOL modernOperation = [op isEqualToString:@"addWorldScriptMessageHandler"] ||
        [op isEqualToString:@"addReplyScriptMessageHandler"] ||
        [op isEqualToString:@"removeWorldScriptMessageHandler"] ||
        [op isEqualToString:@"removeAllWorldScriptMessageHandlers"] ||
        [op isEqualToString:@"removeAllScriptMessageHandlers"] ||
        [op isEqualToString:@"scriptMessageReply"] ||
        [op isEqualToString:@"evaluateJavaScriptInWorld"] ||
        [op isEqualToString:@"callAsyncJavaScript"];
    if (!modernOperation) {
        [self mosaic_modernJavaScriptHandleRecord:record];
        return;
    }

    MOSAICHostedWebViewState* state = [self stateForRecord:record];
    NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class] ? record[@"inputKey"] : nil;
    if (state == nil || inputKey.length == 0 || ![inputKey isEqualToString:state.inputKey]) return;

    if ([op isEqualToString:@"scriptMessageReply"]) {
        NSString* requestID = [record[@"request"] isKindOfClass:NSString.class] ? record[@"request"] : nil;
        void (^reply)(id, NSString*) = requestID.length > 0
            ? MosaicHostedModernPendingReplies(state)[requestID] : nil;
        if (reply == nil) return;
        [MosaicHostedModernPendingReplies(state) removeObjectForKey:requestID];
        NSString* errorText = [record[@"error"] isKindOfClass:NSString.class] ? record[@"error"] : nil;
        reply(MosaicHostedNativeDecodeJavaScriptValue(record[@"value"]), errorText);
        return;
    }

    if ([op isEqualToString:@"evaluateJavaScriptInWorld"] ||
        [op isEqualToString:@"callAsyncJavaScript"]) {
        NSString* requestID = [record[@"request"] isKindOfClass:NSString.class] ? record[@"request"] : nil;
        NSString* script = [record[@"script"] isKindOfClass:NSString.class] ? record[@"script"] : nil;
        if (requestID.length == 0 || script == nil) return;
        NSString* frameURL = [record[@"frameURL"] isKindOfClass:NSString.class] ? record[@"frameURL"] : nil;
        if (frameURL.length > 0) {
            NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:13
                userInfo:@{NSLocalizedDescriptionKey:
                    @"non-main WKFrameInfo targeting requires a live native frame identity"}];
            MosaicHostedSendModernJavaScriptResult(state, requestID, nil, error);
            return;
        }
        NSDictionary* worldDescriptor = [record[@"world"] isKindOfClass:NSDictionary.class]
            ? record[@"world"] : @{ @"kind": @"page" };
        id world = MosaicHostedNativeContentWorld(worldDescriptor);
        if (world == nil) {
            NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:14
                userInfo:@{NSLocalizedDescriptionKey: @"native WKContentWorld unavailable"}];
            MosaicHostedSendModernJavaScriptResult(state, requestID, nil, error);
            return;
        }
        __weak MOSAICHostedWebViewState* weakState = state;
        void (^completion)(id, NSError*) = ^(id value, NSError* error) {
            MOSAICHostedWebViewState* strongState = weakState;
            if (strongState != nil)
                MosaicHostedSendModernJavaScriptResult(strongState, requestID, value, error);
        };
        if ([op isEqualToString:@"evaluateJavaScriptInWorld"]) {
            SEL selector = sel_registerName("evaluateJavaScript:inFrame:inContentWorld:completionHandler:");
            if (![state.webView respondsToSelector:selector]) {
                NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:15
                    userInfo:@{NSLocalizedDescriptionKey: @"native content-world evaluation unavailable"}];
                MosaicHostedSendModernJavaScriptResult(state, requestID, nil, error);
                return;
            }
            ((void (*)(id, SEL, id, id, id, id))objc_msgSend)(
                state.webView, selector, script, nil, world, [completion copy]);
        } else {
            SEL selector = sel_registerName("callAsyncJavaScript:arguments:inFrame:inContentWorld:completionHandler:");
            if (![state.webView respondsToSelector:selector]) {
                NSError* error = [NSError errorWithDomain:@"MosaicHostedWebKit" code:16
                    userInfo:@{NSLocalizedDescriptionKey: @"native async JavaScript evaluation unavailable"}];
                MosaicHostedSendModernJavaScriptResult(state, requestID, nil, error);
                return;
            }
            NSDictionary* arguments = MosaicHostedNativeDecodeJavaScriptValue(record[@"arguments"]);
            if (![arguments isKindOfClass:NSDictionary.class]) arguments = @{};
            ((void (*)(id, SEL, id, id, id, id, id))objc_msgSend)(
                state.webView, selector, script, arguments, nil, world, [completion copy]);
        }
        return;
    }

    id controller = state.userContentController;
    if (controller == nil) return;
    if ([op isEqualToString:@"removeAllScriptMessageHandlers"]) {
        SEL selector = sel_registerName("removeAllScriptMessageHandlers");
        if ([controller respondsToSelector:selector]) ((void (*)(id, SEL))objc_msgSend)(controller, selector);
        [MosaicHostedModernHandlers(state) removeAllObjects];
        [MosaicHostedModernReplyHandlers(state) removeAllObjects];
        return;
    }

    NSDictionary* worldDescriptor = [record[@"world"] isKindOfClass:NSDictionary.class]
        ? record[@"world"] : @{ @"kind": @"page" };
    id world = MosaicHostedNativeContentWorld(worldDescriptor);
    if (world == nil) return;

    if ([op isEqualToString:@"removeAllWorldScriptMessageHandlers"]) {
        SEL selector = sel_registerName("removeAllScriptMessageHandlersFromContentWorld:");
        if ([controller respondsToSelector:selector])
            ((void (*)(id, SEL, id))objc_msgSend)(controller, selector, world);
        NSString* prefix = [NSString stringWithFormat:@"%@:%@:",
            worldDescriptor[@"kind"] ?: @"page", worldDescriptor[@"name"] ?: @""];
        for (NSMutableDictionary* handlers in @[
                MosaicHostedModernHandlers(state), MosaicHostedModernReplyHandlers(state)]) {
            NSArray* keys = [handlers.allKeys filteredArrayUsingPredicate:
                [NSPredicate predicateWithBlock:^BOOL(NSString* key, NSDictionary* bindings) {
                    (void)bindings; return [key hasPrefix:prefix];
                }]];
            [handlers removeObjectsForKeys:keys];
        }
        return;
    }

    NSString* name = [record[@"name"] isKindOfClass:NSString.class] ? record[@"name"] : nil;
    if (name.length == 0) return;
    NSString* key = MosaicHostedNativeWorldKey(worldDescriptor, name);
    if ([op isEqualToString:@"removeWorldScriptMessageHandler"]) {
        SEL selector = sel_registerName("removeScriptMessageHandlerForName:contentWorld:");
        if ([controller respondsToSelector:selector])
            ((void (*)(id, SEL, id, id))objc_msgSend)(controller, selector, name, world);
        [MosaicHostedModernHandlers(state) removeObjectForKey:key];
        [MosaicHostedModernReplyHandlers(state) removeObjectForKey:key];
        return;
    }

    if ([op isEqualToString:@"addReplyScriptMessageHandler"]) {
        MOSAICHostedModernReplyMessageHandler* handler = [MOSAICHostedModernReplyMessageHandler new];
        handler.state = state;
        handler.name = name;
        handler.world = worldDescriptor;
        SEL selector = sel_registerName("addScriptMessageHandlerWithReply:contentWorld:name:");
        if (![controller respondsToSelector:selector]) return;
        ((void (*)(id, SEL, id, id, id))objc_msgSend)(controller, selector, handler, world, name);
        MosaicHostedModernReplyHandlers(state)[key] = handler;
        return;
    }

    MOSAICHostedModernMessageHandler* handler = [MOSAICHostedModernMessageHandler new];
    handler.state = state;
    handler.name = name;
    handler.world = worldDescriptor;
    SEL selector = sel_registerName("addScriptMessageHandler:contentWorld:name:");
    if (![controller respondsToSelector:selector]) return;
    ((void (*)(id, SEL, id, id, id))objc_msgSend)(controller, selector, handler, world, name);
    MosaicHostedModernHandlers(state)[key] = handler;
}
@end

__attribute__((constructor))
static void MosaicHostedInstallModernJavaScriptProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass,
        @selector(mosaic_modernJavaScriptHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
