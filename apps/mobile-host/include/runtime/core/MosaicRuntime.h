/*
 * Mosaic — mobile runtime bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: presentation-neutral bridge to analysis, planning and preparation.
 * Changelog:
 * - 2026-08-31: expose shared bundle minimum-system-version preflight.
 * - 2026-08-27: route AOT generation through the shared preparation service.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Outcome of an AOT execution, ready for presentation.
@interface MOSAICExecutionOutcome : NSObject
@property(nonatomic, assign) BOOL ran;
@property(nonatomic, copy) NSString* title;
@property(nonatomic, copy) NSString* message;
@property(nonatomic, assign) NSTimeInterval duration;
@end

/// Summary of a bundle's runtime plan, for the technical details section.
@interface MOSAICRuntimeSummary : NSObject
@property(nonatomic, copy) NSString* displayName;
@property(nonatomic, copy) NSString* architecture;
@property(nonatomic, assign) NSInteger forwardCount;
@property(nonatomic, assign) NSInteger compatibilityCount;
@property(nonatomic, assign) NSInteger guestCount;
@property(nonatomic, assign) BOOL codeSignatureValid;
@end

/// Runs a guest bundle's AOT image. Executes on the calling thread.
FOUNDATION_EXPORT MOSAICExecutionOutcome* MOSAICRunGuestExecution(NSString* bundlePath);

/// Inspects a bundle without executing it. Returns nil if the bundle cannot
/// be preflighted (missing AOT image, invalid Mach-O, etc.).
FOUNDATION_EXPORT MOSAICRuntimeSummary* _Nullable MOSAICRuntimeSummaryForBundle(NSString* bundlePath);

/// Ensures the AOT image for a guest bundle exists and is current, generating
/// it in Contents/Resources/Mosaic/main.aot when needed. Executes on the
/// calling thread.
FOUNDATION_EXPORT BOOL MOSAICBuildAOTImage(NSString* bundlePath, NSError** error);

/// Detects the guest executable's architecture without requiring an AOT
/// image. Returns @"arm64", @"arm64e", @"x86-64" or nil when unknown.
FOUNDATION_EXPORT NSString* _Nullable MOSAICDetectArchitecture(NSString* bundlePath);

/// Returns whether the architecture can be executed by this host.
FOUNDATION_EXPORT BOOL MOSAICArchitectureIsSupported(NSString* architecture);

/// Checks the minimum system version parsed by the shared ApplicationBundle
/// inspector against the current Apple OS. A missing/malformed requirement is
/// treated as non-blocking and returned in `minimumVersion` when available.
FOUNDATION_EXPORT BOOL MOSAICSystemMeetsBundleMinimumVersion(
    NSString* bundlePath,
    NSString* _Nullable * _Nullable minimumVersion);

/// Returns the structured compatibility report produced by Mosaic's shared
/// analyzer. Values are presentation-neutral so the same report can power the
/// detail sheet, filters and exported diagnostics.
FOUNDATION_EXPORT NSDictionary* _Nullable MOSAICAnalyzeCompatibility(
    NSString* bundlePath, NSError** _Nullable error);

/// Returns the planner decision and all provider candidates for a bundle.
FOUNDATION_EXPORT NSDictionary* _Nullable MOSAICExecutionPlanForBundle(
    NSString* bundlePath, NSError** _Nullable error);

/// Human-readable Markdown suitable for a GitHub issue or diagnostic bundle.
FOUNDATION_EXPORT NSString* _Nullable MOSAICCompatibilityMarkdownForBundle(
    NSString* bundlePath, NSError** _Nullable error);

NS_ASSUME_NONNULL_END
