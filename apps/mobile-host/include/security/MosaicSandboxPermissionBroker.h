/*
 * Mosaic — host-side interactive sandbox permission broker.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Host authority for permission requests emitted by an isolated runner.
/// The runner can request a decision but cannot persist or forge host grants.
@interface MOSAICSandboxPermissionBroker : NSObject

+ (instancetype)sharedBroker;

/// Non-blocking. Scans the generation-bound control directory and schedules
/// prompts on the main queue while runner supervision continues independently.
- (void)processRequestsInDirectory:(NSURL*)directory
                  bundleIdentifier:(NSString*)bundleIdentifier
                   applicationName:(NSString*)applicationName
                       transportID:(NSString*)transportID
                         runnerSlot:(NSUInteger)runnerSlot
                   runnerGeneration:(uint64_t)runnerGeneration;

/// Drops only ephemeral grants belonging to one generation-bound execution.
- (void)clearSessionPermissionsForTransportID:(NSString*)transportID;

@end

NS_ASSUME_NONNULL_END
