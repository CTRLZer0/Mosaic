/*
 * Mosaic — guest launch internal contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: narrow internal seams between launch orchestration, guest preparation,
 * isolated-runner execution and the local development execution path.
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

NS_ASSUME_NONNULL_BEGIN

@interface MOSAICPreparedGuestBundle : NSObject
@property(nonatomic, strong) NSURL* bundleURL;
@property(nonatomic, copy) NSString* cacheKey;
@property(nonatomic, copy) NSString* executableRelativePath;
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

/// Prepares the experimental cross-architecture carrier through the same dyld
/// signing path as native runtime providers. Callers must gate this on DBT support.
FOUNDATION_EXPORT NSString* _Nullable MOSAICPrepareSignedTranslatedGuestDylib(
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
