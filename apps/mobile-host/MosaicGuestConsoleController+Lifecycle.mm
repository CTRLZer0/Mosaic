/*
 * Mosaic — guest lifecycle control.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: forwards close/eviction requests to the exact runner generation and
 * consumes lifecycle-only guest control events without creating a second IPC.
 * Changelog:
 * - 2026-08-30: consume SwiftUI lifecycle events from the shared __MOSAIC_UI__ lane.
 * - 2026-08-29: debounce duplicate close requests while allowing timed retries.
 * - 2026-08-29: initial implementation.
 */
#import "MosaicGuestConsoleController+Lifecycle.h"

#import "MosaicDiagnosticsManager.h"
#import "MosaicLaunch.h"
#import "MosaicRunnerTransport.h"

#import <objc/runtime.h>

NS_ASSUME_NONNULL_BEGIN

static const void* kMosaicLastTerminationRequestTimeKey =
    &kMosaicLastTerminationRequestTimeKey;
static const void* kMosaicSwiftUILifecycleEventKey =
    &kMosaicSwiftUILifecycleEventKey;
static const NSTimeInterval kMosaicTerminationDebounceInterval = 1.25;

@interface MosaicGuestConsoleController (LifecyclePrivateAccess)
@property(nonatomic, copy, nullable) NSString* guestInputKey;
- (void)enqueueGuestState:(NSDictionary*)state;
- (void)mosaic_swiftui_enqueueGuestState:(NSDictionary*)state;
@end

static BOOL MosaicSwiftUIValidateLifecycleEvent(
    MosaicGuestConsoleController* controller,
    NSDictionary* state,
    NSUInteger* slot,
    uint64_t* generation) {
    NSNumber* schema = state[@"schema"];
    NSString* frameKey = state[@"frameKey"];
    NSString* bridge = state[@"bridge"];
    NSString* ownership = state[@"ownership"];
    if (![schema isKindOfClass:NSNumber.class] || schema.integerValue != 1 ||
        ![frameKey isKindOfClass:NSString.class] || frameKey.length == 0 ||
        ![bridge isKindOfClass:NSString.class] || bridge.length == 0 ||
        ![ownership isKindOfClass:NSString.class] || ownership.length == 0) {
        return NO;
    }

    NSUInteger parsedSlot = 0;
    uint64_t parsedGeneration = 0;
    if (!MOSAICRunnerTransportKeyParse(frameKey, &parsedSlot, &parsedGeneration)) {
        return NO;
    }

    // Output is already read from this lease's generation-bound response/log
    // files. Once the controller has the authoritative input key, require the
    // payload identity to match it exactly as an additional fail-closed check.
    NSString* activeKey = controller.guestInputKey;
    if (activeKey.length > 0 && ![activeKey isEqualToString:frameKey]) {
        return NO;
    }

    NSString* declaredSlot = [state[@"slot"] isKindOfClass:NSString.class]
        ? state[@"slot"] : nil;
    NSString* declaredGeneration = [state[@"generation"] isKindOfClass:NSString.class]
        ? state[@"generation"] : nil;
    if (declaredSlot.length > 0 &&
        declaredSlot.unsignedIntegerValue != parsedSlot) {
        return NO;
    }
    if (declaredGeneration.length > 0 &&
        declaredGeneration.unsignedLongLongValue != parsedGeneration) {
        return NO;
    }

    if (slot != NULL) *slot = parsedSlot;
    if (generation != NULL) *generation = parsedGeneration;
    return YES;
}

@implementation MosaicGuestConsoleController (Lifecycle)

+ (void)load {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        Method original = class_getInstanceMethod(self, @selector(enqueueGuestState:));
        Method replacement = class_getInstanceMethod(
            self, @selector(mosaic_swiftui_enqueueGuestState:));
        if (original != NULL && replacement != NULL) {
            method_exchangeImplementations(original, replacement);
        }
    });
}

- (void)mosaic_swiftui_enqueueGuestState:(NSDictionary*)state {
    NSString* kind = [state[@"kind"] isKindOfClass:NSString.class]
        ? state[@"kind"] : nil;
    if (![kind hasPrefix:@"swiftui-"]) {
        // Calls the original enqueueGuestState: after method exchange.
        [self mosaic_swiftui_enqueueGuestState:state];
        return;
    }

    NSUInteger slot = 0;
    uint64_t generation = 0;
    if (!MosaicSwiftUIValidateLifecycleEvent(self, state, &slot, &generation)) {
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            @"SwiftUI lifecycle control event rejected: invalid runner identity/schema"];
        return;
    }

    objc_setAssociatedObject(self, kMosaicSwiftUILifecycleEventKey,
                             [state copy], OBJC_ASSOCIATION_RETAIN_NONATOMIC);

    if ([kind isEqualToString:@"swiftui-app-main"]) {
        NSString* bridge = state[@"bridge"];
        NSString* ownership = state[@"ownership"];
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            [NSString stringWithFormat:
                @"SwiftUI App.main observed via %@ on Slot%lu/g%llu (%@)",
                bridge,
                (unsigned long)slot,
                (unsigned long long)generation,
                ownership]];
        return;
    }

    [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
        [NSString stringWithFormat:@"Unhandled SwiftUI lifecycle event: %@", kind]];
}

- (BOOL)requestGuestProcessTerminationWithReason:(NSString* _Nullable)reason {
    NSString* inputKey = self.guestInputKey;
    if (inputKey.length == 0) return NO;

    NSTimeInterval now = NSDate.timeIntervalSinceReferenceDate;
    NSNumber* previous = objc_getAssociatedObject(self, kMosaicLastTerminationRequestTimeKey);
    if (previous != nil && now - previous.doubleValue < kMosaicTerminationDebounceInterval) {
        // Treat a duplicate close gesture/Dock command as already accepted. The
        // authoritative terminal callback still owns destruction; after the
        // debounce interval the caller may retry if the guest has not exited.
        return YES;
    }

    BOOL accepted = MOSAICRequestGuestTermination(inputKey,
        reason.length > 0 ? reason : @"Terminazione richiesta dall'utente.");
    if (accepted) {
        objc_setAssociatedObject(self, kMosaicLastTerminationRequestTimeKey, @(now),
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return accepted;
}

@end

NS_ASSUME_NONNULL_END
