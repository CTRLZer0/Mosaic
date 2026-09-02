/*
 * Mosaic — runner resource manager.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: cold-runner admission, memory-pressure accounting and LRU eviction.
 * Changelog:
 * - 2026-08-29: make LRU focus ownership scene-aware.
 * - 2026-08-29: initial adaptive four-slot resource policy.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@class MosaicGuestConsoleController;

typedef NS_ENUM(NSInteger, MOSAICRunnerMemoryPressureState) {
    MOSAICRunnerMemoryPressureStateNormal = 0,
    MOSAICRunnerMemoryPressureStateWarning,
    MOSAICRunnerMemoryPressureStateCritical,
};

FOUNDATION_EXPORT NSNotificationName const MOSAICRunnerResourceStateDidChangeNotification;

@interface MOSAICRunnerResourceReservation : NSObject
@property(nonatomic, readonly, copy) NSString* token;
@property(nonatomic, readonly, copy) NSString* appKey;
@end

/// Global policy above the fixed runner-slot pool. Runner processes are never
/// kept warm merely to fill capacity: a reservation is metadata only and an
/// appex starts exclusively when Mosaic launches an actual guest.
@interface MOSAICRunnerResourceManager : NSObject

+ (instancetype)sharedManager;

@property(nonatomic, readonly) NSUInteger activeGuestCount;
@property(nonatomic, readonly) NSUInteger reservedGuestCount;
@property(nonatomic, readonly) NSUInteger activeGuestLimit;
@property(nonatomic, readonly) MOSAICRunnerMemoryPressureState memoryPressureState;

/// Reserves one admission position before expensive AOT preparation. Pending
/// reservations count against the current resource limit so concurrent scenes
/// cannot race past memory policy even before a runner lease is acquired.
- (nullable MOSAICRunnerResourceReservation*)reserveGuestForAppKey:(NSString*)appKey
                                                             error:(NSError* _Nullable * _Nullable)error;
- (void)cancelReservation:(nullable MOSAICRunnerResourceReservation*)reservation;
- (void)attachReservation:(MOSAICRunnerResourceReservation*)reservation
              toController:(MosaicGuestConsoleController*)controller;

/// Called by the guest presenter when launch acceptance becomes authoritative.
- (void)guestController:(MosaicGuestConsoleController*)controller
   didStartWithInputKey:(NSString*)inputKey;
- (void)guestControllerDidTerminate:(MosaicGuestConsoleController*)controller;

/// Focus is the LRU authority. `ownerKey` must identify the presentation scene
/// (for example one UIWindowScene session). Multiple independent scenes may
/// protect different guests simultaneously. Passing nil clears only that
/// owner's focus, never another scene's ownership.
- (void)noteFocusForGuestController:(nullable MosaicGuestConsoleController*)controller
                            ownerKey:(NSString*)ownerKey;

/// Compatibility entry point for callers that do not yet own a scene token.
/// It uses one process-local legacy owner and must not be used by multi-scene UI.
- (void)noteFocusForGuestController:(nullable MosaicGuestConsoleController*)controller;

/// Consumes the runner's low-frequency heartbeat (`rss=…MB avail=…MB`).
- (void)noteRunnerOutputLine:(NSString*)line
          fromGuestController:(MosaicGuestConsoleController*)controller;

/// Requests a controlled process-level stop through the generation-bound
/// runner control channel. Returns NO when no evictable live guest exists.
- (BOOL)requestEvictionOfLeastRecentlyUsedGuestWithReason:(NSString*)reason;

/// Read-only diagnostic state for Performance Center.
- (NSArray<NSDictionary<NSString*, id>*>*)sessionSnapshots;

@end

NS_ASSUME_NONNULL_END
