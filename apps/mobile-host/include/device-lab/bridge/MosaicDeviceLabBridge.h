/*
 * Mosaic — mobile Device Lab diagnostics bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: read-only Objective-C bridge from the real mobile runtime state to
 * the shared Swift Device Lab collector. It intentionally exposes plain,
 * serialization-friendly dictionaries instead of duplicating runtime logic.
 * Changelog:
 * - 2026-08-30: initial AOT, runner, package and application diagnostics bridge.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@interface MOSAICDeviceLabBridge : NSObject

/// One dictionary per imported application. The AOT fields are produced by
/// mosaic::aot::AOTHealthInspector and therefore match preparation semantics.
+ (NSArray<NSDictionary<NSString*, id>*>*)aotInventory;

/// Current runner/package health counters and immutable runner slot snapshots.
+ (NSDictionary<NSString*, id>*)runtimeState;

/// Valid active .mosaicpack file names as seen by the runtime activation view.
+ (NSArray<NSString*>*)activeSupportPacks;

/// Lightweight application inventory used by experiment/plugin frontends.
+ (NSArray<NSDictionary<NSString*, id>*>*)applicationInventory;

@end

NS_ASSUME_NONNULL_END
