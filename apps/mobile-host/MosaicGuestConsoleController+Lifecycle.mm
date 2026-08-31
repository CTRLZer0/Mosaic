/*
 * Mosaic — guest lifecycle control.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: forwards close/eviction requests to the exact runner generation and
 * consumes lifecycle-only guest control events without creating a second IPC.
 * Changelog:
 * - 2026-08-31: retain bounded generic SwiftUI App/Body type observations.
 * - 2026-08-30: validate SwiftUI scene instance create/update/close ordering.
 * - 2026-08-30: consume SwiftUI lifecycle events from the shared __MOSAIC_UI__ lane.
 * - 2026-08-29: debounce duplicate close requests while allowing timed retries.
 * - 2026-08-29: initial implementation.
 */
#import "MosaicGuestConsoleController+Lifecycle.h"

#import "MosaicDiagnosticsManager.h"
#import "MosaicLaunch.h"
#import "MosaicRunnerTransport.h"

#import <objc/runtime.h>
#include <math.h>

NS_ASSUME_NONNULL_BEGIN

static const void* kMosaicLastTerminationRequestTimeKey =
    &kMosaicLastTerminationRequestTimeKey;
static const void* kMosaicSwiftUILifecycleEventKey =
    &kMosaicSwiftUILifecycleEventKey;
static const void* kMosaicSwiftUIAppTypeObservationKey =
    &kMosaicSwiftUIAppTypeObservationKey;
static const void* kMosaicSwiftUISceneInstancesKey =
    &kMosaicSwiftUISceneInstancesKey;
static const NSTimeInterval kMosaicTerminationDebounceInterval = 1.25;
static const NSUInteger kMosaicSwiftUIAppTypeMaximumBytes = 4 * 1024;
static const NSUInteger kMosaicSwiftUIBodyTypeMaximumBytes = 32 * 1024;

@interface MosaicGuestConsoleController (LifecyclePrivateAccess)
@property(nonatomic, copy, nullable) NSString* guestInputKey;
- (void)enqueueGuestState:(NSDictionary*)state;
- (void)mosaic_swiftui_enqueueGuestState:(NSDictionary*)state;
@end

static BOOL MosaicDecimalString(NSString* value) {
    if (![value isKindOfClass:NSString.class] || value.length == 0) return NO;
    static NSCharacterSet* nonDigits;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        nonDigits = NSCharacterSet.decimalDigitCharacterSet.invertedSet;
    });
    return [value rangeOfCharacterFromSet:nonDigits].location == NSNotFound;
}

static BOOL MosaicBoundedUTF8String(id value, NSUInteger maximumBytes, BOOL allowEmpty) {
    if (![value isKindOfClass:NSString.class]) return NO;
    NSString* string = (NSString*)value;
    if (!allowEmpty && string.length == 0) return NO;
    NSUInteger bytes = [string lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    return bytes != NSNotFound && bytes <= maximumBytes;
}

static BOOL MosaicSwiftUIValidateLifecycleEvent(
    MosaicGuestConsoleController* controller,
    NSDictionary* state,
    NSUInteger* slot,
    uint64_t* generation) {
    NSNumber* schema = state[@"schema"];
    NSString* frameKey = state[@"frameKey"];
    if (![schema isKindOfClass:NSNumber.class] || schema.integerValue != 1 ||
        ![frameKey isKindOfClass:NSString.class] || frameKey.length == 0) {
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
        (!MosaicDecimalString(declaredSlot) ||
         declaredSlot.unsignedIntegerValue != parsedSlot)) {
        return NO;
    }
    if (declaredGeneration.length > 0 &&
        (!MosaicDecimalString(declaredGeneration) ||
         declaredGeneration.unsignedLongLongValue != parsedGeneration)) {
        return NO;
    }

    if (slot != NULL) *slot = parsedSlot;
    if (generation != NULL) *generation = parsedGeneration;
    return YES;
}

static BOOL MosaicSwiftUIValidateSceneGeometry(NSDictionary* state) {
    NSNumber* x = state[@"x"];
    NSNumber* y = state[@"y"];
    NSNumber* width = state[@"width"];
    NSNumber* height = state[@"height"];
    if (![x isKindOfClass:NSNumber.class] || ![y isKindOfClass:NSNumber.class] ||
        ![width isKindOfClass:NSNumber.class] || ![height isKindOfClass:NSNumber.class]) {
        return NO;
    }
    const double xValue = x.doubleValue;
    const double yValue = y.doubleValue;
    const double widthValue = width.doubleValue;
    const double heightValue = height.doubleValue;
    return isfinite(xValue) && isfinite(yValue) &&
           isfinite(widthValue) && isfinite(heightValue) &&
           widthValue > 0.0 && heightValue > 0.0;
}

static NSMutableSet<NSString*>* MosaicSwiftUISceneInstances(
    MosaicGuestConsoleController* controller) {
    NSMutableSet<NSString*>* instances = objc_getAssociatedObject(
        controller, kMosaicSwiftUISceneInstancesKey);
    if (instances != nil) return instances;
    instances = [NSMutableSet set];
    objc_setAssociatedObject(controller, kMosaicSwiftUISceneInstancesKey,
                             instances, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return instances;
}

static NSString* MosaicSwiftUIValidatedSceneInstanceID(NSDictionary* state) {
    NSString* instanceID = [state[@"instanceID"] isKindOfClass:NSString.class]
        ? state[@"instanceID"] : nil;
    if (!MosaicDecimalString(instanceID) || instanceID.unsignedLongLongValue == 0) {
        return nil;
    }
    return instanceID;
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

    if ([kind isEqualToString:@"swiftui-app-type"]) {
        NSString* bridge = [state[@"bridge"] isKindOfClass:NSString.class]
            ? state[@"bridge"] : nil;
        NSString* ownership = [state[@"ownership"] isKindOfClass:NSString.class]
            ? state[@"ownership"] : nil;
        NSString* appType = [state[@"appType"] isKindOfClass:NSString.class]
            ? state[@"appType"] : nil;
        NSString* bodyType = [state[@"bodyType"] isKindOfClass:NSString.class]
            ? state[@"bodyType"] : nil;
        if (![bridge isEqualToString:@"msui-generic-app-v1"] ||
            ![ownership isEqualToString:@"inspection-only"] ||
            !MosaicBoundedUTF8String(appType, kMosaicSwiftUIAppTypeMaximumBytes, NO) ||
            !MosaicBoundedUTF8String(bodyType, kMosaicSwiftUIBodyTypeMaximumBytes, NO)) {
            [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
                @"SwiftUI App type observation rejected: malformed or oversized payload"];
            return;
        }

        // This is intentionally evidence only. Storing the bounded immutable
        // observation lets diagnostics/differential tooling correlate the
        // concrete App/Body selected by the guest without converting an ABI
        // observation into an executable semantic contract.
        NSDictionary* observation = @{
            @"bridge" : bridge,
            @"ownership" : ownership,
            @"appType" : appType,
            @"bodyType" : bodyType,
            @"slot" : @(slot),
            @"generation" : @(generation),
        };
        objc_setAssociatedObject(self, kMosaicSwiftUIAppTypeObservationKey,
                                 observation, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            [NSString stringWithFormat:@"SwiftUI App type observed: %@ → %@ on Slot%lu/g%llu",
             appType, bodyType,
             (unsigned long)slot,
             (unsigned long long)generation]];
        return;
    }

    if ([kind isEqualToString:@"swiftui-app-main"]) {
        NSString* bridge = [state[@"bridge"] isKindOfClass:NSString.class]
            ? state[@"bridge"] : nil;
        NSString* ownership = [state[@"ownership"] isKindOfClass:NSString.class]
            ? state[@"ownership"] : nil;
        if (bridge.length == 0 || ownership.length == 0) {
            [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
                @"SwiftUI App.main event rejected: missing bridge/ownership"];
            return;
        }
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            [NSString stringWithFormat:
                @"SwiftUI App.main observed via %@ on Slot%lu/g%llu (%@)",
                bridge,
                (unsigned long)slot,
                (unsigned long long)generation,
                ownership]];
        return;
    }

    NSString* instanceID = MosaicSwiftUIValidatedSceneInstanceID(state);
    if (instanceID.length == 0) {
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            [NSString stringWithFormat:@"%@ rejected: invalid scene instance id", kind]];
        return;
    }

    NSMutableSet<NSString*>* instances = MosaicSwiftUISceneInstances(self);
    if ([kind isEqualToString:@"swiftui-scene-create"]) {
        NSString* semanticID = [state[@"semanticID"] isKindOfClass:NSString.class]
            ? state[@"semanticID"] : nil;
        NSString* sceneKind = [state[@"sceneKind"] isKindOfClass:NSString.class]
            ? state[@"sceneKind"] : nil;
        static NSSet<NSString*>* supportedKinds;
        static dispatch_once_t sceneKindsOnce;
        dispatch_once(&sceneKindsOnce, ^{
            supportedKinds = [NSSet setWithArray:@[
                @"window-group", @"window", @"settings", @"document"
            ]];
        });
        if (semanticID.length == 0 || semanticID.length > 1024 ||
            ![supportedKinds containsObject:sceneKind] ||
            !MosaicSwiftUIValidateSceneGeometry(state)) {
            [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
                @"SwiftUI scene create rejected: invalid semantic descriptor"];
            return;
        }

        @synchronized (self) {
            if ([instances containsObject:instanceID]) {
                [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
                    @"SwiftUI scene create rejected: duplicate instance id"];
                return;
            }
            [instances addObject:instanceID];
        }
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            [NSString stringWithFormat:@"SwiftUI scene created %@ (%@/%@)",
             instanceID, sceneKind, semanticID]];
        return;
    }

    if ([kind isEqualToString:@"swiftui-scene-update"]) {
        if (!MosaicSwiftUIValidateSceneGeometry(state)) {
            [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
                @"SwiftUI scene update rejected: invalid geometry"];
            return;
        }
        @synchronized (self) {
            if (![instances containsObject:instanceID]) {
                [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
                    @"SwiftUI scene update rejected: unknown instance id"];
                return;
            }
        }
        // Deliberately do not shadow geometry/focus/visibility here. Once the
        // managed bridge is enabled those values go directly to WindowServer.
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            [NSString stringWithFormat:@"SwiftUI scene updated %@", instanceID]];
        return;
    }

    if ([kind isEqualToString:@"swiftui-scene-close"]) {
        @synchronized (self) {
            if (![instances containsObject:instanceID]) {
                [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
                    @"SwiftUI scene close rejected: unknown instance id"];
                return;
            }
            [instances removeObject:instanceID];
        }
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            [NSString stringWithFormat:@"SwiftUI scene closed %@", instanceID]];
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
