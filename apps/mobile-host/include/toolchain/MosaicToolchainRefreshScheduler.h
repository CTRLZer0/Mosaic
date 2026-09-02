/*
 * Mosaic — toolchain source background refresh scheduler.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: BGAppRefresh integration for best-effort periodic source checks.
 * Changelog: 2026-08-29 — initial scheduler.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSString* const MOSAICToolchainRefreshTaskIdentifier;

@interface MosaicToolchainRefreshScheduler : NSObject
/// Must be called during process startup before UIKit finishes launching.
+ (void)registerScheduler;
/// Replaces the pending request with one aligned to the earliest enabled source.
+ (void)scheduleNextRefresh;
@end

NS_ASSUME_NONNULL_END
