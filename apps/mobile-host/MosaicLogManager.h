/*
 * Mosaic — mobile run journal.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: append-only run metadata and console log persistence.
 * Changelog:
 * - 2026-08-27: serialize journal mutations and preserve append semantics.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// One captured guest run (its console output plus journal metadata).
@interface MOSAICLogSession : NSObject
@property(nonatomic, copy) NSString* logID;
@property(nonatomic, copy) NSString* appName;

/// Journal metadata captured at session begin.
@property(nonatomic, copy, nullable) NSString* appVersion;
@property(nonatomic, copy, nullable) NSString* bundleIdentifier;
@property(nonatomic, copy, nullable) NSString* architecture;
@property(nonatomic, copy, nullable) NSString* deviceModel;     // e.g. "iPad13,18"
@property(nonatomic, copy, nullable) NSString* systemVersion;   // e.g. "26.2"
@property(nonatomic, copy, nullable) NSString* mosaicVersion;   // host build, e.g. "0.1.0"

@property(nonatomic, strong) NSDate* startedAt;
@property(nonatomic, strong, nullable) NSDate* endedAt;
@property(nonatomic, assign) BOOL crashed;      // session started but never finished
@property(nonatomic, copy, nullable) NSString* outcome;  // title from launch result
- (NSString*)displayTitle;
@end

/// Captures guest stdout/stderr into per-session files under Documents/Logs,
/// and detects crashes: if a session is started but the host never records its
/// end (because the guest crashed the process), it is flagged on next launch.
@interface MOSAICLogManager : NSObject

+ (instancetype)sharedManager;

/// Directory where log files live (Documents/Logs).
- (NSURL*)logsDirectory;

/// All recorded sessions, newest first.
- (NSArray<MOSAICLogSession*>*)sessions;

/// Number of sessions flagged as crashes.
- (NSInteger)crashCount;

/// Marks a new run as in-progress (persisted so a crash is detectable).
/// Captures device + host + app metadata into the session journal.
- (NSString*)beginSessionForApp:(NSString*)appName
                     appVersion:(nullable NSString*)appVersion
               bundleIdentifier:(nullable NSString*)bundleIdentifier;

/// Appends a console line to the given session.
- (void)appendLine:(NSString*)line toSession:(NSString*)logID;

/// Marks the session finished normally.
- (void)endSession:(NSString*)logID outcome:(nullable NSString*)outcome;

/// Called at host startup: flags any in-progress session from a previous run.
- (void)reconcileIncompleteSessions;

/// Full console text of a session (for display/export).
- (NSString*)contentsForSession:(MOSAICLogSession*)session;

/// Exports the log file to a temporary URL the share sheet can hand out.
- (nullable NSURL*)exportURLForSession:(MOSAICLogSession*)session;

- (void)deleteSession:(MOSAICLogSession*)session;

#pragma mark - Grouping / filtering helpers

/// Distinct app names that have at least one session, sorted alphabetically.
- (NSArray<NSString*>*)appNames;

/// Sessions for a single app, newest first.
- (NSArray<MOSAICLogSession*>*)sessionsForApp:(NSString*)appName;

/// Distinct Mosaic host versions present in an app's sessions (for filters).
- (NSArray<NSString*>*)mosaicVersionsForApp:(NSString*)appName;

@end

NS_ASSUME_NONNULL_END
