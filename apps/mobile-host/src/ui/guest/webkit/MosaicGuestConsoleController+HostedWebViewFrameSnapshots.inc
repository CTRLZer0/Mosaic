/*
 * Mosaic — hosted native WebKit frame snapshots
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: preserves the exact transient WKFrameInfo objects supplied by native
 *         WebKit behind generation-bound opaque tokens. A token identifies one
 *         observed WKFrameInfo snapshot, not a logical frame across callbacks.
 *
 * Changelog:
 * - 2026-08-31: add bounded native WKFrameInfo snapshot retention and lookup.
 */

static char MosaicHostedFrameSnapshotTokenKey;
static char MosaicHostedFrameSnapshotsKey;
static char MosaicHostedFrameSnapshotOrderKey;
static const NSUInteger MosaicHostedFrameSnapshotLimit = 256;

static NSMutableDictionary<NSString*, id>* MosaicHostedFrameSnapshots(
    MOSAICHostedWebViewState* state) {
    NSMutableDictionary* snapshots = objc_getAssociatedObject(
        state, &MosaicHostedFrameSnapshotsKey);
    if (snapshots == nil) {
        snapshots = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(state, &MosaicHostedFrameSnapshotsKey, snapshots,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return snapshots;
}

static NSMutableArray<NSString*>* MosaicHostedFrameSnapshotOrder(
    MOSAICHostedWebViewState* state) {
    NSMutableArray* order = objc_getAssociatedObject(state, &MosaicHostedFrameSnapshotOrderKey);
    if (order == nil) {
        order = [NSMutableArray array];
        objc_setAssociatedObject(state, &MosaicHostedFrameSnapshotOrderKey, order,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return order;
}

static NSString* MosaicHostedRetainFrameSnapshot(MOSAICHostedWebViewState* state,
                                                  id frameInfo) {
    if (state == nil || frameInfo == nil) return nil;
    NSString* token = objc_getAssociatedObject(frameInfo, &MosaicHostedFrameSnapshotTokenKey);
    if (token.length == 0) {
        token = NSUUID.UUID.UUIDString;
        objc_setAssociatedObject(frameInfo, &MosaicHostedFrameSnapshotTokenKey, token,
                                 OBJC_ASSOCIATION_COPY_NONATOMIC);
    }

    NSMutableDictionary* snapshots = MosaicHostedFrameSnapshots(state);
    NSMutableArray* order = MosaicHostedFrameSnapshotOrder(state);
    if (snapshots[token] == nil) {
        snapshots[token] = frameInfo;
        [order addObject:token];
    }
    while (order.count > MosaicHostedFrameSnapshotLimit) {
        NSString* oldest = order.firstObject;
        [order removeObjectAtIndex:0];
        if (oldest.length > 0) [snapshots removeObjectForKey:oldest];
    }
    return token;
}

static id MosaicHostedNativeFrameSnapshot(MOSAICHostedWebViewState* state,
                                           NSString* token) {
    if (state == nil || token.length == 0) return nil;
    return MosaicHostedFrameSnapshots(state)[token];
}

static NSDictionary* MosaicHostedNativeSecurityOriginPayload(id origin) {
    if (origin == nil) return @{};
    id scheme = MosaicHostedSend0(origin, "protocol");
    id host = MosaicHostedSend0(origin, "host");
    SEL portSelector = sel_registerName("port");
    NSInteger port = [origin respondsToSelector:portSelector]
        ? ((NSInteger (*)(id, SEL))objc_msgSend)(origin, portSelector) : 0;
    return @{
        @"protocol": [scheme isKindOfClass:NSString.class] ? scheme : @"",
        @"host": [host isKindOfClass:NSString.class] ? host : @"",
        @"port": @(port),
    };
}

static NSDictionary* MosaicHostedFramePayload(MOSAICHostedWebViewState* state,
                                               id frameInfo) {
    if (state == nil || frameInfo == nil) return @{};
    NSString* token = MosaicHostedRetainFrameSnapshot(state, frameInfo);
    if (token.length == 0) return @{};

    NSURLRequest* request = MosaicHostedSend0(frameInfo, "request");
    NSMutableDictionary* payload = [MosaicHostedRequestPayload(request) mutableCopy];
    payload[@"frameToken"] = token;

    SEL mainSelector = sel_registerName("isMainFrame");
    if ([frameInfo respondsToSelector:mainSelector]) {
        payload[@"frameIsMain"] = @(((BOOL (*)(id, SEL))objc_msgSend)(
            frameInfo, mainSelector));
    }
    id origin = MosaicHostedSend0(frameInfo, "securityOrigin");
    NSDictionary* originPayload = MosaicHostedNativeSecurityOriginPayload(origin);
    if (originPayload.count > 0) payload[@"frameSecurityOrigin"] = originPayload;
    return payload;
}

static void MosaicHostedReleaseFrameSnapshots(MOSAICHostedWebViewState* state) {
    if (state == nil) return;
    [MosaicHostedFrameSnapshots(state) removeAllObjects];
    [MosaicHostedFrameSnapshotOrder(state) removeAllObjects];
}

@interface MOSAICHostedWebViewManager (MosaicHostedFrameSnapshotProvider)
- (void)mosaic_frameSnapshotSendScriptMessage:(id)message
                                         state:(MOSAICHostedWebViewState*)state
                                          name:(NSString*)name;
- (void)mosaic_frameSnapshotHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedFrameSnapshotProvider)
- (void)mosaic_frameSnapshotSendScriptMessage:(id)message
                                         state:(MOSAICHostedWebViewState*)state
                                          name:(NSString*)name {
    id body = MosaicHostedSend0(message, "body") ?: @"";
    id frameInfo = MosaicHostedSend0(message, "frameInfo");
    NSMutableDictionary* event = [@{
        @"kind": @"webViewScriptMessage",
        @"name": name ?: @"",
        @"body": body,
    } mutableCopy];
    [event addEntriesFromDictionary:MosaicHostedFramePayload(state, frameInfo)];
    MosaicHostedSendGuestEvent(state, event);
}

- (void)mosaic_frameSnapshotHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    if ([op isEqualToString:@"destroy"]) {
        MOSAICHostedWebViewState* state = [self stateForRecord:record];
        if (state != nil) MosaicHostedReleaseFrameSnapshots(state);
    }
    [self mosaic_frameSnapshotHandleRecord:record];
}
@end

__attribute__((constructor))
static void MosaicHostedInstallFrameSnapshotProvider(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;

    Method sendMessage = class_getInstanceMethod(
        managerClass, @selector(sendScriptMessage:state:name:));
    Method framedSendMessage = class_getInstanceMethod(
        managerClass, @selector(mosaic_frameSnapshotSendScriptMessage:state:name:));
    if (sendMessage != NULL && framedSendMessage != NULL)
        method_exchangeImplementations(sendMessage, framedSendMessage);

    Method handle = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method framedHandle = class_getInstanceMethod(
        managerClass, @selector(mosaic_frameSnapshotHandleRecord:));
    if (handle != NULL && framedHandle != NULL)
        method_exchangeImplementations(handle, framedHandle);
}
