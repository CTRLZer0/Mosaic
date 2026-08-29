/*
 * Mosaic — guest lifecycle control.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: forwards close/eviction requests to the exact runner generation.
 * Changelog:
 * - 2026-08-29: debounce duplicate close requests while allowing timed retries.
 * - 2026-08-29: initial implementation.
 */
#import "MosaicGuestConsoleController+Lifecycle.h"

#import "MosaicLaunch.h"

#import <objc/runtime.h>

NS_ASSUME_NONNULL_BEGIN

static const void* kMosaicLastTerminationRequestTimeKey =
    &kMosaicLastTerminationRequestTimeKey;
static const NSTimeInterval kMosaicTerminationDebounceInterval = 1.25;

@interface MosaicGuestConsoleController (LifecyclePrivateAccess)
@property(nonatomic, copy, nullable) NSString* guestInputKey;
@end

@implementation MosaicGuestConsoleController (Lifecycle)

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
