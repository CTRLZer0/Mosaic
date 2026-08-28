/*
 * Mosaic — iOS isolated runner-slot coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Objective-C bridge from mobile lifecycle code to RunnerSlotPool.
 * Changelog:
 * - 2026-08-28: initial generation-bound lease and sanitization contract.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@interface MOSAICRunnerLease : NSObject <NSCopying>
@property(nonatomic, assign) NSUInteger slotIndex;
@property(nonatomic, assign) uint64_t generation;
@property(nonatomic, copy) NSString* appKey;
@property(nonatomic, copy) NSString* extensionIdentifier;
@property(nonatomic, copy) NSString* appGroupIdentifier;
@end

/// Mobile authority for the fixed pool of OS-isolated AOT runner identities.
/// This object does not launch guests itself; it owns only lease/sanitization
/// semantics so execution transport and UI cannot accidentally reuse a dirty
/// runner identity.
@interface MOSAICRunnerSlotCoordinator : NSObject

+ (instancetype)sharedCoordinator;

@property(nonatomic, readonly) NSUInteger capacity;

/// Acquires a clean runner identity for an application. Returns nil if all
/// slots are occupied/awaiting sanitization or if the packaged slot identity is
/// not accessible to the host entitlement set.
- (nullable MOSAICRunnerLease*)acquireLeaseForAppKey:(NSString*)appKey
                                               error:(NSError* _Nullable * _Nullable)error;

/// Releases a lease and asynchronously wipes the corresponding slot app-group.
/// Completion runs on the main queue. The slot becomes Ready only after the
/// exact lease generation has been sanitized successfully.
- (void)releaseLease:(MOSAICRunnerLease*)lease
          completion:(void (^_Nullable)(NSError* _Nullable error))completion;

/// Verifies that the host can resolve every configured slot app-group and that
/// an embedded extension with the expected bundle identifier exists.
- (BOOL)isStrictSlotPackagingAvailable;

@end

NS_ASSUME_NONNULL_END
