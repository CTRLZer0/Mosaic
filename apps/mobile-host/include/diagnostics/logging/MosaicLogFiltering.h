/*
 * Mosaic — log filtering utilities.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: non-destructive verbosity filtering and bounded run-log I/O.
 * Changelog:
 * - 2026-08-29: add direct file-copy export to avoid materializing large logs in memory.
 * - 2026-08-29: initial implementation.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@class MOSAICLogSession;

typedef NS_ENUM(NSInteger, MOSAICLogSeverity) {
    MOSAICLogSeverityTrace = 0,
    MOSAICLogSeverityDebug,
    MOSAICLogSeverityInfo,
    MOSAICLogSeverityWarning,
    MOSAICLogSeverityError,
};

typedef NS_ENUM(NSInteger, MOSAICLogVerbosityFilter) {
    /// Preserve every line, including trace/verbose chatter.
    MOSAICLogVerbosityFilterAll = 0,
    /// Hide trace/verbose chatter while retaining debug and higher.
    MOSAICLogVerbosityFilterDebug,
    /// Retain ordinary informational output, warnings and errors.
    MOSAICLogVerbosityFilterInfo,
    /// Retain warnings and errors only.
    MOSAICLogVerbosityFilterWarning,
    /// Retain errors/fatal diagnostics only.
    MOSAICLogVerbosityFilterError,
};

FOUNDATION_EXPORT NSString* const MOSAICLogVerbosityPreferenceKey;

FOUNDATION_EXPORT MOSAICLogVerbosityFilter MOSAICStoredLogVerbosityFilter(void);
FOUNDATION_EXPORT void MOSAICStoreLogVerbosityFilter(MOSAICLogVerbosityFilter filter);
FOUNDATION_EXPORT NSString* MOSAICLogVerbosityFilterTitle(MOSAICLogVerbosityFilter filter);
FOUNDATION_EXPORT NSString* MOSAICLogVerbosityFilterShortTitle(MOSAICLogVerbosityFilter filter);

/// Heuristic severity classification for unstructured stdout/stderr. Mosaic
/// never drops data based on this classification; it is only a presentation
/// filter for already-persisted run logs.
FOUNDATION_EXPORT MOSAICLogSeverity MOSAICLogSeverityForLine(NSString* line);

/// Filters a bounded text preview. Continuation lines such as stack frames and
/// indented diagnostics inherit the preceding explicit severity so filtering
/// does not separate an error from its backtrace.
FOUNDATION_EXPORT NSString* MOSAICFilterLogText(NSString* text,
                                                MOSAICLogVerbosityFilter filter,
                                                NSUInteger* _Nullable visibleLineCount,
                                                NSUInteger* _Nullable totalLineCount);

/// Reads only the tail required for the on-screen viewer instead of loading an
/// arbitrarily large log into memory.
FOUNDATION_EXPORT NSString* MOSAICLoadLogPreview(MOSAICLogSession* session,
                                                 NSUInteger maximumBytes,
                                                 BOOL* _Nullable truncated,
                                                 unsigned long long* _Nullable fileSize);
FOUNDATION_EXPORT unsigned long long MOSAICLogFileSize(MOSAICLogSession* session);

/// Flushes active writers and copies the persisted run file directly into a
/// shareable temporary file. This keeps export O(1) in additional text memory
/// even for very large logs.
FOUNDATION_EXPORT NSURL* _Nullable MOSAICExportLogFileCopy(MOSAICLogSession* session);

NS_ASSUME_NONNULL_END
