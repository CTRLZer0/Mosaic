/*
 * Mosaic — Android mobile guest session bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#import <Foundation/Foundation.h>
#import "MosaicLaunch.h"

NS_ASSUME_NONNULL_BEGIN

#if defined(MOSAIC_WITH_ANDROID_RUNTIME)
FOUNDATION_EXPORT MOSAICGuestLaunchResult* MOSAICLaunchAndroidGuest(
    NSString* packageRoot,
    void (^_Nullable outputHandler)(NSString* line),
    MOSAICGuestTerminationHandler _Nullable terminationHandler);

FOUNDATION_EXPORT BOOL MOSAICAndroidGuestOwnsInputKey(NSString* inputKey);
FOUNDATION_EXPORT BOOL MOSAICAndroidRequestGuestTermination(
    NSString* inputKey, NSString* _Nullable reason);
#endif

NS_ASSUME_NONNULL_END
