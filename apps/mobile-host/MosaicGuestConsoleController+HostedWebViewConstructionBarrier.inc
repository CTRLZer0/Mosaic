/*
 * Mosaic — hosted WebKit construction transaction barrier
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: delays native WKWebView materialization until the guest completes
 *         its entire Objective-C initializer chain. This gives framework
 *         adapters one deterministic pre-return phase for scripts, content
 *         worlds and other configuration without timers or native re-creation.
 * Changelog:
 * - 2026-08-31: introduce explicit webViewConstructionComplete barrier.
 */

static char MosaicHostedConstructionEnvelopesKey;

static NSMutableDictionary<NSString*, NSDictionary*>*
MosaicHostedConstructionEnvelopes(MOSAICHostedWebViewManager* manager) {
    NSMutableDictionary* value = objc_getAssociatedObject(manager,
        &MosaicHostedConstructionEnvelopesKey);
    if (value == nil) {
        value = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(manager, &MosaicHostedConstructionEnvelopesKey, value,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return value;
}

@interface MOSAICHostedWebViewManager (MosaicHostedConstructionBarrier)
- (void)mosaic_constructionBarrierHandleRecord:(NSDictionary*)record;
@end

@implementation MOSAICHostedWebViewManager (MosaicHostedConstructionBarrier)
- (void)mosaic_constructionBarrierHandleRecord:(NSDictionary*)record {
    NSString* op = [record[@"op"] isKindOfClass:NSString.class] ? record[@"op"] : nil;
    NSString* webViewID = [record[@"id"] isKindOfClass:NSString.class] ? record[@"id"] : nil;

    if ([op isEqualToString:@"webViewConfiguration"] && webViewID.length > 0) {
        NSString* inputKey = [record[@"inputKey"] isKindOfClass:NSString.class]
            ? record[@"inputKey"] : nil;
        NSUInteger slotIndex = NSNotFound;
        uint64_t generation = 0;
        if (inputKey.length == 0 ||
            !MOSAICRunnerTransportKeyParse(inputKey, &slotIndex, &generation) ||
            MOSAICRunnerAppGroupForInputKey(inputKey).length == 0) return;
        MosaicHostedConstructionEnvelopes(self)[webViewID] = [record copy];
        return;
    }

    if ([op isEqualToString:@"webViewConstructionComplete"] && webViewID.length > 0) {
        NSDictionary* envelope = MosaicHostedConstructionEnvelopes(self)[webViewID];
        [MosaicHostedConstructionEnvelopes(self) removeObjectForKey:webViewID];
        if (envelope != nil) [self mosaic_constructionBarrierHandleRecord:envelope];
        return;
    }

    if ([op isEqualToString:@"destroy"] && webViewID.length > 0) {
        [MosaicHostedConstructionEnvelopes(self) removeObjectForKey:webViewID];
    }
    [self mosaic_constructionBarrierHandleRecord:record];
}
@end

__attribute__((constructor))
static void MosaicHostedInstallConstructionBarrier(void) {
    Class managerClass = NSClassFromString(@"MOSAICHostedWebViewManager");
    if (managerClass == Nil) return;
    Method current = class_getInstanceMethod(managerClass, @selector(handleRecord:));
    Method replacement = class_getInstanceMethod(managerClass,
        @selector(mosaic_constructionBarrierHandleRecord:));
    if (current != NULL && replacement != NULL) method_exchangeImplementations(current, replacement);
}
