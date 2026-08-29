/*
 * Mosaic — guest lifecycle control.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: forwards close/eviction requests to the exact runner generation.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#import "MosaicGuestConsoleController+Lifecycle.h"

#import "MosaicLaunch.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicGuestConsoleController (LifecyclePrivateAccess)
@property(nonatomic, copy, nullable) NSString* guestInputKey;
@end

@implementation MosaicGuestConsoleController (Lifecycle)

- (BOOL)requestGuestProcessTerminationWithReason:(NSString* _Nullable)reason {
    NSString* inputKey = self.guestInputKey;
    if (inputKey.length == 0) return NO;
    return MOSAICRequestGuestTermination(inputKey,
        reason.length > 0 ? reason : @"Terminazione richiesta dall'utente.");
}

@end

NS_ASSUME_NONNULL_END
