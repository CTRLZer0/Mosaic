/*
 * Mosaic — log filtering utilities.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: non-destructive verbosity filtering and bounded run-log I/O.
 * Changelog:
 * - 2026-08-29: copy persisted logs directly for export instead of loading them as NSString.
 * - 2026-08-29: cache classifier token tables and recognize common structured log levels.
 * - 2026-08-29: initial implementation.
 */
#import "MosaicLogFiltering.h"

#import "MosaicLogManager.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

NSString* const MOSAICLogVerbosityPreferenceKey = @"MOSAICLogVerbosityFilter";

static BOOL MOSAICLineContainsAny(NSString* lower, NSArray<NSString*>* needles) {
    for (NSString* needle in needles) {
        if ([lower containsString:needle]) return YES;
    }
    return NO;
}

static NSArray<NSString*>* MOSAICErrorTokens(void) {
    static NSArray<NSString*>* tokens;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        tokens = @[
            @"[fatal]", @"<fault>", @"<error>", @" fatal:", @"fatal ",
            @"[error]", @" error:", @"error ", @"exception", @"assertion failed",
            @"assert failed", @"panic", @"segfault", @"segmentation fault", @"abort",
            @"crash", @"failed", @"failure", @"unhandled", @"uncaught", @"errno=",
            @"error="
        ];
    });
    return tokens;
}

static NSArray<NSString*>* MOSAICWarningTokens(void) {
    static NSArray<NSString*>* tokens;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        tokens = @[
            @"[warn]", @"[warning]", @"<warning>", @" warning:", @"warning ",
            @"deprecated", @"fallback", @"timed out", @"timeout", @"retrying", @"retry "
        ];
    });
    return tokens;
}

static NSArray<NSString*>* MOSAICTraceTokens(void) {
    static NSArray<NSString*>* tokens;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        tokens = @[ @"[trace]", @"<trace>", @" trace:", @"[verbose]", @" verbose:", @"[spam]" ];
    });
    return tokens;
}

static NSArray<NSString*>* MOSAICDebugTokens(void) {
    static NSArray<NSString*>* tokens;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        tokens = @[ @"[debug]", @"<debug>", @" debug:", @"[dbg]", @" dbg:" ];
    });
    return tokens;
}

static MOSAICLogSeverity MOSAICClassifyLogLine(NSString* line, BOOL* explicitSeverity) {
    NSString* lower = [line stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet].lowercaseString;
    if (explicitSeverity != NULL) *explicitSeverity = NO;
    if (lower.length == 0) return MOSAICLogSeverityInfo;

    BOOL harmlessZeroError = [lower containsString:@"error=0"] || [lower containsString:@"errno=0"];
    if ([lower hasPrefix:@"fatal"] || [lower hasPrefix:@"error"] || [lower hasPrefix:@"e/"] ||
        (!harmlessZeroError && MOSAICLineContainsAny(lower, MOSAICErrorTokens()))) {
        if (explicitSeverity != NULL) *explicitSeverity = YES;
        return MOSAICLogSeverityError;
    }

    if ([lower hasPrefix:@"warn"] || [lower hasPrefix:@"w/"] ||
        MOSAICLineContainsAny(lower, MOSAICWarningTokens())) {
        if (explicitSeverity != NULL) *explicitSeverity = YES;
        return MOSAICLogSeverityWarning;
    }

    if ([lower hasPrefix:@"trace"] || [lower hasPrefix:@"verbose"] ||
        MOSAICLineContainsAny(lower, MOSAICTraceTokens())) {
        if (explicitSeverity != NULL) *explicitSeverity = YES;
        return MOSAICLogSeverityTrace;
    }

    if ([lower hasPrefix:@"debug"] || [lower hasPrefix:@"dbg"] || [lower hasPrefix:@"d/"] ||
        MOSAICLineContainsAny(lower, MOSAICDebugTokens())) {
        if (explicitSeverity != NULL) *explicitSeverity = YES;
        return MOSAICLogSeverityDebug;
    }

    if ([lower hasPrefix:@"info"] || [lower hasPrefix:@"i/"] ||
        [lower containsString:@"[info]"] || [lower containsString:@"<info>"] ||
        [lower containsString:@"<notice>"] || [lower containsString:@" info:"]) {
        if (explicitSeverity != NULL) *explicitSeverity = YES;
    }
    return MOSAICLogSeverityInfo;
}

static BOOL MOSAICLooksLikeContinuation(NSString* line) {
    if (line.length == 0) return NO;
    unichar first = [line characterAtIndex:0];
    if ([[NSCharacterSet whitespaceCharacterSet] characterIsMember:first]) return YES;
    NSString* trimmed = [line stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
    NSString* lower = trimmed.lowercaseString;
    return [lower hasPrefix:@"at "] || [lower hasPrefix:@"#"] ||
           [lower hasPrefix:@"0x"] || [lower hasPrefix:@"caused by:"] ||
           [lower hasPrefix:@"reason:"] || [lower hasPrefix:@"stack:"] ||
           [lower hasPrefix:@"backtrace:"] || [lower hasPrefix:@"thread "];
}

static MOSAICLogSeverity MOSAICMinimumSeverityForFilter(MOSAICLogVerbosityFilter filter) {
    switch (filter) {
        case MOSAICLogVerbosityFilterAll: return MOSAICLogSeverityTrace;
        case MOSAICLogVerbosityFilterDebug: return MOSAICLogSeverityDebug;
        case MOSAICLogVerbosityFilterInfo: return MOSAICLogSeverityInfo;
        case MOSAICLogVerbosityFilterWarning: return MOSAICLogSeverityWarning;
        case MOSAICLogVerbosityFilterError: return MOSAICLogSeverityError;
    }
    return MOSAICLogSeverityInfo;
}

MOSAICLogVerbosityFilter MOSAICStoredLogVerbosityFilter(void) {
    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
    if ([defaults objectForKey:MOSAICLogVerbosityPreferenceKey] == nil) {
        return MOSAICLogVerbosityFilterInfo;
    }
    NSInteger value = [defaults integerForKey:MOSAICLogVerbosityPreferenceKey];
    return (MOSAICLogVerbosityFilter)MIN(MAX(value, MOSAICLogVerbosityFilterAll),
                                         MOSAICLogVerbosityFilterError);
}

void MOSAICStoreLogVerbosityFilter(MOSAICLogVerbosityFilter filter) {
    NSInteger value = MIN(MAX((NSInteger)filter, MOSAICLogVerbosityFilterAll),
                          MOSAICLogVerbosityFilterError);
    [NSUserDefaults.standardUserDefaults setInteger:value forKey:MOSAICLogVerbosityPreferenceKey];
}

NSString* MOSAICLogVerbosityFilterTitle(MOSAICLogVerbosityFilter filter) {
    switch (filter) {
        case MOSAICLogVerbosityFilterAll: return MOSAICL(@"logs.filter.all");
        case MOSAICLogVerbosityFilterDebug: return MOSAICL(@"logs.filter.debug");
        case MOSAICLogVerbosityFilterInfo: return MOSAICL(@"logs.filter.info");
        case MOSAICLogVerbosityFilterWarning: return MOSAICL(@"logs.filter.warning");
        case MOSAICLogVerbosityFilterError: return MOSAICL(@"logs.filter.error");
    }
    return MOSAICL(@"logs.filter.info");
}

NSString* MOSAICLogVerbosityFilterShortTitle(MOSAICLogVerbosityFilter filter) {
    switch (filter) {
        case MOSAICLogVerbosityFilterAll: return MOSAICL(@"logs.filter.all_short");
        case MOSAICLogVerbosityFilterDebug: return MOSAICL(@"logs.filter.debug_short");
        case MOSAICLogVerbosityFilterInfo: return MOSAICL(@"logs.filter.info_short");
        case MOSAICLogVerbosityFilterWarning: return MOSAICL(@"logs.filter.warning_short");
        case MOSAICLogVerbosityFilterError: return MOSAICL(@"logs.filter.error_short");
    }
    return MOSAICL(@"logs.filter.info_short");
}

MOSAICLogSeverity MOSAICLogSeverityForLine(NSString* line) {
    return MOSAICClassifyLogLine(line ?: @"", NULL);
}

NSString* MOSAICFilterLogText(NSString* text,
                              MOSAICLogVerbosityFilter filter,
                              NSUInteger* visibleLineCount,
                              NSUInteger* totalLineCount) {
    NSArray<NSString*>* lines = [(text ?: @"") componentsSeparatedByCharactersInSet:
        NSCharacterSet.newlineCharacterSet];
    NSMutableArray<NSString*>* visible = [NSMutableArray arrayWithCapacity:lines.count];
    MOSAICLogSeverity minimum = MOSAICMinimumSeverityForFilter(filter);
    MOSAICLogSeverity inheritedSeverity = MOSAICLogSeverityInfo;
    BOOL inheritedWasExplicit = NO;
    BOOL previousLineVisible = NO;
    NSUInteger nonEmptyTotal = 0;
    NSUInteger nonEmptyVisible = 0;

    for (NSString* line in lines) {
        if (line.length == 0) {
            if (previousLineVisible && visible.count > 0 && ![visible.lastObject isEqualToString:@""]) {
                [visible addObject:@""];
            }
            continue;
        }
        nonEmptyTotal += 1;

        BOOL explicitSeverity = NO;
        MOSAICLogSeverity severity = MOSAICClassifyLogLine(line, &explicitSeverity);
        BOOL continuation = MOSAICLooksLikeContinuation(line);
        if (!explicitSeverity && inheritedWasExplicit && continuation) {
            severity = inheritedSeverity;
            explicitSeverity = YES;
        }
        if (explicitSeverity) {
            inheritedSeverity = severity;
            inheritedWasExplicit = YES;
        } else if (!continuation) {
            inheritedSeverity = MOSAICLogSeverityInfo;
            inheritedWasExplicit = NO;
        }

        BOOL include = severity >= minimum;
        previousLineVisible = include;
        if (!include) continue;
        [visible addObject:line];
        nonEmptyVisible += 1;
    }

    while ([visible.lastObject isEqualToString:@""]) [visible removeLastObject];
    if (visibleLineCount != NULL) *visibleLineCount = nonEmptyVisible;
    if (totalLineCount != NULL) *totalLineCount = nonEmptyTotal;
    if (visible.count == 0) return @"";
    return [visible componentsJoinedByString:@"\n"];
}

static NSURL* MOSAICLogURLForSession(MOSAICLogSession* session) {
    NSString* fileName = session.logFileName.length > 0
        ? session.logFileName
        : [NSString stringWithFormat:@"%@.log", session.logID ?: @""];
    return [MOSAICLogManager.sharedManager.logsDirectory URLByAppendingPathComponent:fileName];
}

static NSString* MOSAICSafeExportComponent(NSString* value) {
    if (value.length == 0) return @"app";
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* result = [NSMutableString string];
    NSUInteger count = MIN(value.length, (NSUInteger)48);
    for (NSUInteger index = 0; index < count; ++index) {
        unichar character = [value characterAtIndex:index];
        [result appendString:[allowed characterIsMember:character]
            ? [NSString stringWithCharacters:&character length:1] : @"-"];
    }
    return result.length > 0 ? result : @"app";
}

unsigned long long MOSAICLogFileSize(MOSAICLogSession* session) {
    if (session == nil) return 0;
    NSDictionary<NSFileAttributeKey, id>* attributes =
        [NSFileManager.defaultManager attributesOfItemAtPath:MOSAICLogURLForSession(session).path
                                                       error:nil];
    return [attributes[NSFileSize] unsignedLongLongValue];
}

NSString* MOSAICLoadLogPreview(MOSAICLogSession* session,
                               NSUInteger maximumBytes,
                               BOOL* truncated,
                               unsigned long long* fileSize) {
    if (truncated != NULL) *truncated = NO;
    if (fileSize != NULL) *fileSize = 0;
    if (session == nil || maximumBytes == 0) return @"";

    NSURL* url = MOSAICLogURLForSession(session);
    unsigned long long size = MOSAICLogFileSize(session);
    if (fileSize != NULL) *fileSize = size;
    if (size == 0) return @"";

    unsigned long long offset = size > maximumBytes ? size - maximumBytes : 0;
    if (truncated != NULL) *truncated = offset > 0;

    NSFileHandle* handle = [NSFileHandle fileHandleForReadingFromURL:url error:nil];
    if (handle == nil) return @"";
    @try {
        [handle seekToFileOffset:offset];
    } @catch (__unused NSException* exception) {
        [handle closeFile];
        return @"";
    }
    NSData* data = [handle readDataToEndOfFile];
    [handle closeFile];
    if (data.length == 0) return @"";

    NSString* decoded = nil;
    NSUInteger maximumPrefixSkip = MIN((NSUInteger)4, data.length);
    for (NSUInteger skip = 0; skip < maximumPrefixSkip && decoded == nil; ++skip) {
        NSData* candidate = skip == 0 ? data
            : [data subdataWithRange:NSMakeRange(skip, data.length - skip)];
        decoded = [[NSString alloc] initWithData:candidate encoding:NSUTF8StringEncoding];
    }
    if (decoded == nil) {
        decoded = [[NSString alloc] initWithData:data encoding:NSISOLatin1StringEncoding] ?: @"";
    }

    if (offset > 0) {
        NSRange newline = [decoded rangeOfCharacterFromSet:NSCharacterSet.newlineCharacterSet];
        if (newline.location != NSNotFound && NSMaxRange(newline) < decoded.length) {
            decoded = [decoded substringFromIndex:NSMaxRange(newline)];
        }
    }
    return decoded ?: @"";
}

NSURL* _Nullable MOSAICExportLogFileCopy(MOSAICLogSession* session) {
    if (session == nil) return nil;
    MOSAICLogManager* manager = MOSAICLogManager.sharedManager;
    [manager flushActiveSessions];

    NSURL* source = MOSAICLogURLForSession(session);
    if (![NSFileManager.defaultManager fileExistsAtPath:source.path]) return nil;

    NSString* fileName = [NSString stringWithFormat:@"%@-run-%04ld-%@.log",
        MOSAICSafeExportComponent(session.appName), (long)session.runNumber,
        session.shortRunID.lowercaseString.length > 0 ? session.shortRunID.lowercaseString : @"run"];
    NSURL* destination = [[NSURL fileURLWithPath:NSTemporaryDirectory()]
        URLByAppendingPathComponent:fileName];
    [NSFileManager.defaultManager removeItemAtURL:destination error:nil];
    NSError* error = nil;
    if (![NSFileManager.defaultManager copyItemAtURL:source toURL:destination error:&error]) return nil;
    return destination;
}

NS_ASSUME_NONNULL_END
