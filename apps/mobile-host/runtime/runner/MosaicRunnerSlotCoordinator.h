/*
 * Mosaic — iOS isolated runner-slot coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Objective-C bridge from mobile lifecycle code to RunnerSlotPool.
 * Changelog:
 * - 2026-08-30: expose immutable runner health snapshots for Device Lab.
 * - 2026-08-29: distinguish confirmed termination sanitization from ambiguous quarantine.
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

/// Called only after runner termination is confirmed. Releases the generation,
/// wipes the corresponding slot app-group and marks that exact generation clean.
/// Completion runs on the main queue; reuse is impossible before sanitization.
- (void)releaseLease:(MOSAICRunnerLease*)lease
          completion:(void (^_Nullable)(NSError* _Nullable error))completion;

/// Called when the host lost authoritative termination state after a request
/// may have started (for example an extension timeout). The lease transitions
/// to NeedsSanitization but its app-group is deliberately NOT wiped or marked
/// clean: a process that may still be alive must never race a new generation.
- (void)quarantineLease:(MOSAICRunnerLease*)lease;

/// Verifies that the host can resolve every configured slot app-group and that
/// an embedded extension with the expected bundle identifier exists.
- (BOOL)isStrictSlotPackagingAvailable;

/// Immutable, serialization-friendly state used by diagnostics/Device Lab.
/// Each dictionary contains index, generation, state, appKey, extension/group
/// identifiers and whether that concrete packaged identity is accessible.
- (NSArray<NSDictionary<NSString*, id>*>*)diagnosticSnapshot;

@end

NS_ASSUME_NONNULL_END
