/*
 * Mosaic — hosted native WebKit core hardening
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: tightens shared provider primitives without duplicating browser
 *         behavior: sidecars are strictly slot-bound, inherited script-message
 *         handlers are replaced idempotently, and no-argument WebKit selectors
 *         keep their exact Objective-C ABI.
 * Changelog:
 * - 2026-08-31: add strict sidecar, handler-rebind and removeAllUserScripts guards.
 */

@interface MOSAICHostedWebViewManager (MosaicHostedCoreHardening)
- (NSData*)mosaic_strictConsumeSidecar:(NSString*)relative
                               inputKey:(NSString*)inputKey
                         expectedLength:(NSUInteger)expectedLength;
- (void)mosaic_rebindMessageHandlerRecord:(NSDictionary*)record
                                    state:(MOSAICHostedWebViewState*)state;
- (void)mosaic_hardenedHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedCoreHardening)
- (NSData*)mosaic_strictConsumeSidecar:(NSString*)relative
                               inputKey:(NSString*)inputKey
                         expectedLength:(NSUInteger)expectedLength {
    NSString* safeKey = inputKey.length > 0 ? inputKey : nil;
    NSString* prefix = safeKey.length > 0
        ? [NSString stringWithFormat:@"MosaicRunner/webview-sidecars/%@/", safeKey] : nil;
    if (safeKey.length == 0 || relative.length == 0 || ![relative hasPrefix:prefix]) return nil;
    NSString* leaf = [relative substringFromIndex:prefix.length];
    if (leaf.length == 0 || [leaf containsString:@"/"] || [leaf containsString:@".."] ||
        ![leaf.pathExtension isEqualToString:@"bin"]) return nil;

    NSString* group = MOSAICRunnerAppGroupForInputKey(safeKey);
    if (group.length == 0) return nil;
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:group];
    if (groupURL == nil) return nil;
    NSURL* root = [[[groupURL URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"webview-sidecars" isDirectory:YES]
        URLByAppendingPathComponent:safeKey isDirectory:YES];
    NSURL* fileURL = [root URLByAppendingPathComponent:leaf isDirectory:NO];
    NSData* data = [NSData dataWithContentsOfURL:fileURL
                                        options:NSDataReadingMappedIfSafe
                                          error:nil];
    if (data == nil || (expectedLength > 0 && data.length != expectedLength)) return nil;
    [NSFileManager.defaultManager removeItemAtURL:fileURL error:nil];
    return data;
}

- (void)mosaic_rebindMessageHandlerRecord:(NSDictionary*)record
                                    state:(MOSAICHostedWebViewState*)state {
    NSString* name = [record[@"name"] isKindOfClass:NSString.class] ? record[@"name"] : nil;
    if (name.length > 0 && state.userContentController != nil && state.messageHandlers[name] == nil) {
        SEL removeSelector = sel_registerName("removeScriptMessageHandlerForName:");
        if ([state.userContentController respondsToSelector:removeSelector]) {
            @try {
                ((void (*)(id, SEL, id))objc_msgSend)(
                    state.userContentController, removeSelector, name);
            } @catch (__unused NSException* exception) {}
        }
    }
    [self mosaic_rebindMessageHandlerRecord:record state:state];
}

- (void)mosaic_hardenedHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    if ([op isEqualToString:@"removeAllUserScripts"]) {
        MOSAICHostedWebViewState* state = [self stateForRecord:record];
        NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class]
            ? record[@"inputKey"] : nil;
        if (state == nil || inputKey.length == 0 || ![inputKey isEqualToString:state.inputKey]) return;
        SEL selector = sel_registerName("removeAllUserScripts");
        if ([state.userContentController respondsToSelector:selector])
            ((void (*)(id, SEL))objc_msgSend)(state.userContentController, selector);
        return;
    }
    [self mosaic_hardenedHandleRecord:record];
}
@end

__attribute__((constructor))
static void MosaicHostedInstallCoreHardening(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method consume = class_getInstanceMethod(managerClass,
        @selector(consumeSidecar:inputKey:expectedLength:));
    Method strictConsume = class_getInstanceMethod(managerClass,
        @selector(mosaic_strictConsumeSidecar:inputKey:expectedLength:));
    if (consume != NULL && strictConsume != NULL) method_exchangeImplementations(consume, strictConsume);

    Method addHandler = class_getInstanceMethod(managerClass,
        @selector(addMessageHandlerRecord:state:));
    Method rebindHandler = class_getInstanceMethod(managerClass,
        @selector(mosaic_rebindMessageHandlerRecord:state:));
    if (addHandler != NULL && rebindHandler != NULL)
        method_exchangeImplementations(addHandler, rebindHandler);

    Method handle = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method hardened = class_getInstanceMethod(managerClass, @selector(mosaic_hardenedHandleRecord:));
    if (handle != NULL && hardened != NULL) method_exchangeImplementations(handle, hardened);
}
