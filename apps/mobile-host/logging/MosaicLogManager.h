/*
 * Mosaic — mobile run journal.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: append-only, run-scoped console persistence and metadata.
 * Changelog:
 * - 2026-08-29: add visible run identity, per-run files and multi-active-session bookkeeping.
 * - 2026-08-27: serialize journal mutations and preserve append semantics.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MOSAICLogSessionDidBeginNotification;
FOUNDATION_EXPORT NSNotificationName const MOSAICLogSessionDidEndNotification;

/// One captured guest run. Every launch receives a new UUID, monotonically
/// increasing per-app run number and independent log file.
@interface MOSAICLogSession : NSObject
@property(nonatomic, copy) NSString* logID;
@property(nonatomic, copy) NSString* appName;
@property(nonatomic, assign) NSInteger runNumber;
@property(nonatomic, copy, nullable) NSString* hostRunID;
@property(nonatomic, copy, nullable) NSString* logFileName;

/// Journal metadata captured at session begin.
@property(nonatomic, copy, nullable) NSString* appVersion;
@property(nonatomic, copy, nullable) NSString* bundleIdentifier;
@property(nonatomic, copy, nullable) NSString* architecture;
@property(nonatomic, copy, nullable) NSString* deviceModel;
@property(nonatomic, copy, nullable) NSString* systemVersion;
@property(nonatomic, copy, nullable) NSString* mosaicVersion;

@property(nonatomic, strong) NSDate* startedAt;
@property(nonatomic, strong, nullable) NSDate* endedAt;
@property(nonatomic, assign) BOOL crashed;
@property(nonatomic, copy, nullable) NSString* outcome;

/// Eight-character form used by list UI; the full UUID remains available in
/// details and exports.
- (NSString*)shortRunID;
- (NSString*)displayTitle;
- (NSTimeInterval)duration;
@end

/// Captures guest stdout/stderr into immutable per-run files under
/// Documents/Logs. A later launch never reuses the previous run's file.
@interface MOSAICLogManager : NSObject

+ (instancetype)sharedManager;

@property(nonatomic, readonly, copy) NSString* hostRunID;

- (NSURL*)logsDirectory;
- (NSArray<MOSAICLogSession*>*)sessions;
- (NSInteger)crashCount;
- (NSInteger)activeSessionCount;

/// Starts a new run and returns its globally unique run UUID.
- (NSString*)beginSessionForApp:(NSString*)appName
                     appVersion:(nullable NSString*)appVersion
               bundleIdentifier:(nullable NSString*)bundleIdentifier;

- (void)appendLine:(NSString*)line toSession:(NSString*)logID;
- (void)endSession:(NSString*)logID outcome:(nullable NSString*)outcome;
- (void)reconcileIncompleteSessions;
- (void)flushActiveSessions;

- (NSString*)contentsForSession:(MOSAICLogSession*)session;
- (nullable NSURL*)exportURLForSession:(MOSAICLogSession*)session;
- (void)deleteSession:(MOSAICLogSession*)session;

#pragma mark - Grouping / filtering helpers

- (NSArray<NSString*>*)appNames;
- (NSArray<MOSAICLogSession*>*)sessionsForApp:(NSString*)appName;
- (NSArray<NSString*>*)mosaicVersionsForApp:(NSString*)appName;

@end

NS_ASSUME_NONNULL_END
