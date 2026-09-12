/*
 * Mosaic — guest launch internal contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: narrow internal seams between launch orchestration, guest preparation,
 * isolated-runner execution and the local development execution path.
 * Changelog:
 * - 2026-09-01: add Legacy32 data-bundle + signed AOT carrier staging seam.
 * - 2026-08-31: carry native UIKit guest identity through the shared runner pipeline.
 */
#pragma once

#import <Foundation/Foundation.h>
#import <TargetConditionals.h>

#ifdef __cplusplus
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#endif

#import "MosaicLaunch.h"

@class MOSAICRunnerLease;
@class MOSAICLegacy32PreparedArtifact;

NS_ASSUME_NONNULL_BEGIN

@interface MOSAICPreparedGuestBundle : NSObject
@property(nonatomic, strong) NSURL* bundleURL;
@property(nonatomic, copy) NSString* cacheKey;
@property(nonatomic, copy) NSString* executableRelativePath;
@property(nonatomic, copy) NSString* guestKind;
@property(nonatomic, copy, nullable) NSString* bundleIdentifier;
@property(nonatomic, assign) NSTimeInterval startupGracePeriod;
@end

FOUNDATION_EXPORT NSArray<NSString*>* _Nullable MOSAICValidateGuestArguments(
    NSArray<NSString*>* _Nullable arguments, NSError** error);

FOUNDATION_EXPORT NSString* MOSAICGuestLeaseAppKey(NSString* bundlePath);

FOUNDATION_EXPORT NSString* _Nullable MOSAICPrepareSignedGuestDylib(
    NSString* bundlePath,
    NSString* signingIdentifier,
    NSString* _Nullable cacheTag,
    NSError** error);

#if TARGET_OS_IOS
FOUNDATION_EXPORT MOSAICPreparedGuestBundle* _Nullable MOSAICPrepareSharedGuestBundle(
    NSString* bundlePath,
    NSString* signedMainPath,
    NSString* appGroupIdentifier,
    NSString* runnerExtensionIdentifier,
    void (^_Nullable outputHandler)(NSString* line),
    NSError** error);

/// Stages an ARM32 bundle as guest data plus the already compiled/signed AOT32
/// artifacts. The original ARM32 Mach-O is never dlopened or granted host
/// execute permission; the runner consumes the signed carrier instead.
FOUNDATION_EXPORT MOSAICPreparedGuestBundle* _Nullable MOSAICPrepareLegacy32RunnerBundle(
    NSString* bundlePath,
    MOSAICLegacy32PreparedArtifact* artifact,
    NSString* appGroupIdentifier,
    void (^_Nullable outputHandler)(NSString* line),
    NSError** error);

FOUNDATION_EXPORT void MOSAICRecycleRunnerLease(
    MOSAICRunnerLease* lease,
    void (^_Nullable outputHandler)(NSString* line));

FOUNDATION_EXPORT void MOSAICQuarantineRunnerLease(
    MOSAICRunnerLease* lease,
    void (^_Nullable outputHandler)(NSString* line),
    NSString* reason);

FOUNDATION_EXPORT MOSAICGuestLaunchResult* MOSAICLaunchPreparedGuestInRunner(
    MOSAICPreparedGuestBundle* preparedBundle,
    MOSAICRunnerLease* lease,
    NSArray<NSString*>* guestArguments,
    NSDictionary<NSString*, id>* launchOptions,
    NSDate* startedAt,
    void (^_Nullable outputHandler)(NSString* line),
    MOSAICGuestTerminationHandler _Nullable terminationHandler);
#else
FOUNDATION_EXPORT MOSAICGuestLaunchResult* MOSAICLaunchSignedGuestLocally(
    NSString* bundlePath,
    NSString* dylibPath,
    NSArray<NSString*>* validatedArguments,
    NSDate* startedAt,
    void (^_Nullable outputHandler)(NSString* line));
#endif

NS_ASSUME_NONNULL_END
