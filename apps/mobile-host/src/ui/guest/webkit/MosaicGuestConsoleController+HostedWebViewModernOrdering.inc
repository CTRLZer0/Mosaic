/*
 * Mosaic — hosted WebKit modern-handler ordering guard
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: makes content-world/reply handler registration idempotent so the
 *         guest may safely replay pre-construction registrations after its
 *         WKWebView init completes without creating duplicate native handlers.
 * Changelog:
 * - 2026-08-31: replace existing native handler before replay registration.
 */

@interface MOSAICHostedWebViewManager (MosaicHostedModernOrdering)
- (void)mosaic_modernOrderingHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedModernOrdering)
- (void)mosaic_modernOrderingHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    if ([op isEqualToString:@"addWorldScriptMessageHandler"] ||
        [op isEqualToString:@"addReplyScriptMessageHandler"]) {
        MOSAICHostedWebViewState* state = [self stateForRecord:record];
        NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class]
            ? record[@"inputKey"] : nil;
        NSString* name = [record[@"name"] isKindOfClass:NSString.class]
            ? record[@"name"] : nil;
        NSDictionary* worldDescriptor = [record[@"world"] isKindOfClass:NSDictionary.class]
            ? record[@"world"] : @{ @"kind": @"page" };
        if (state != nil && inputKey.length > 0 && [inputKey isEqualToString:state.inputKey] &&
            name.length > 0) {
            NSString* key = MosaicHostedNativeWorldKey(worldDescriptor, name);
            if (MosaicHostedModernHandlers(state)[key] != nil ||
                MosaicHostedModernReplyHandlers(state)[key] != nil) {
                id world = MosaicHostedNativeContentWorld(worldDescriptor);
                SEL removeSelector = sel_registerName(
                    "removeScriptMessageHandlerForName:contentWorld:");
                if (world != nil && [state.userContentController respondsToSelector:removeSelector]) {
                    ((void (*)(id, SEL, id, id))objc_msgSend)(
                        state.userContentController, removeSelector, name, world);
                }
                [MosaicHostedModernHandlers(state) removeObjectForKey:key];
                [MosaicHostedModernReplyHandlers(state) removeObjectForKey:key];
            }
        }
    }
    [self mosaic_modernOrderingHandleRecord:record];
}
@end

__attribute__((constructor))
static void MosaicHostedInstallModernOrderingGuard(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass,
        @selector(mosaic_modernOrderingHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
