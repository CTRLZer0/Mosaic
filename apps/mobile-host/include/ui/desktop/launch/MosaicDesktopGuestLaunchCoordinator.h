/*
 * Mosaic — desktop guest launch coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: asynchronous launch preflight separated from desktop presentation.
 * Changelog:
 * - 2026-08-29: publish authoritative terminal guest lifecycle notifications.
 */
#import <Foundation/Foundation.h>

@class MOSAICLibraryEntry;
@class MosaicGuestConsoleController;

NS_ASSUME_NONNULL_BEGIN

/// Posted on the main queue with the MOSAICLibraryEntry as `object` whenever
/// preparation fails before a guest controller is handed to its presenter.
FOUNDATION_EXPORT NSNotificationName const MOSAICGuestPreparationDidFailNotification;

/// Posted on the main queue after a previously live runner generation emits an
/// authoritative terminal response. `object` is the exact guest controller;
/// userInfo contains the `MOSAICGuestLaunchResult` under `result`.
FOUNDATION_EXPORT NSNotificationName const MOSAICGuestDidTerminateNotification;

@interface MosaicDesktopGuestLaunchCoordinator : NSObject
+ (instancetype)sharedCoordinator;

/// YES only when each concurrent guest is actually bound to a distinct
/// generation-owned runner slot/app-group. The desktop must not infer this from
/// its ability to draw multiple windows.
@property(nonatomic, readonly) BOOL supportsConcurrentIsolatedGuests;

- (void)prepareControllerForEntry:(MOSAICLibraryEntry*)entry
                       completion:(void (^)(MosaicGuestConsoleController* _Nullable controller,
                                            NSError* _Nullable error))completion;

- (void)prepareControllerForEntry:(MOSAICLibraryEntry*)entry
                         arguments:(NSArray<NSString*>*)arguments
                        completion:(void (^)(MosaicGuestConsoleController* _Nullable controller,
                                             NSError* _Nullable error))completion;
@end

NS_ASSUME_NONNULL_END
