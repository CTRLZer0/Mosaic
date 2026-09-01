/*
 * Mosaic — Legacy32 mobile-host integration.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 integration. This surface is deliberately separate
 * from native ARM64 architecture support so callers cannot confuse translated
 * ARMv7 execution with direct host execution.
 */
#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@interface MOSAICLegacy32PreparedArtifact : NSObject
@property(nonatomic, strong) NSURL* artifactURL;
@property(nonatomic, strong) NSURL* carrierURL;
@property(nonatomic, copy) NSString* cacheKey;
@property(nonatomic, copy) NSString* architecture;
@property(nonatomic, copy) NSString* mainGuestPath;
@property(nonatomic, assign) NSUInteger imageCount;
@property(nonatomic, assign) NSUInteger blockCount;
@property(nonatomic, assign) NSUInteger staticSeedCount;
@property(nonatomic, assign) uint64_t dyldBindCount;
@property(nonatomic, assign) BOOL cacheHit;
@end

/// Returns YES only when the application executable has a valid ARMv7/ARMv7s
/// slice accepted by the Legacy32 iOS 10.3.x profile. Universal apps should
/// still prefer the existing native ARM64 route when that route is available.
FOUNDATION_EXPORT BOOL MOSAICBundleUsesLegacyARM32(
    NSString* bundlePath,
    NSString* _Nullable * _Nullable architecture,
    NSError** _Nullable error);

/// Generates or reuses an immutable .mo32 artifact plus a signed ARM64 carrier
/// in the selected runner app-group cache. All ARM32 -> AArch64 translation
/// happens before the runner request starts. The carrier is signed specifically
/// for the acquired runner extension identity and contains no guest data pages.
FOUNDATION_EXPORT MOSAICLegacy32PreparedArtifact* _Nullable
MOSAICPrepareLegacy32Artifact(
    NSString* bundlePath,
    NSString* appGroupIdentifier,
    NSString* runnerExtensionIdentifier,
    void (^_Nullable outputHandler)(NSString* line),
    NSError** _Nullable error);

/// Stable UI/planner label for the experimental provider.
FOUNDATION_EXPORT NSString* MOSAICLegacy32ProviderName(void);

NS_ASSUME_NONNULL_END
