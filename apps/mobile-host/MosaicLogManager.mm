/*
 * Mosaic — mobile run journal.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: append-only, run-scoped console persistence and metadata.
 * Changelog:
 * - 2026-08-29: harden interrupted-run recovery and close stale file handles explicitly.
 * - 2026-08-29: give every launch an explicit run number, UUID and immutable log file.
 * - 2026-08-29: support multiple active run IDs and amortize file synchronization.
 * - 2026-08-27: serialize journal mutations and preserve append semantics.
 */
#import "MosaicLogManager.h"

#import <sys/utsname.h>
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

NSNotificationName const MOSAICLogSessionDidBeginNotification =
    @"dev.mosaic.log.session-did-begin";
NSNotificationName const MOSAICLogSessionDidEndNotification =
    @"dev.mosaic.log.session-did-end";

static NSString* const kSessionListFile = @"sessions.plist";
static NSString* const kLegacyActiveKey = @"active";
static NSString* const kActiveSessionsKey = @"activeSessions";
static NSString* const kSessionsKey = @"sessions";
static const NSUInteger kFlushLineInterval = 64;
static const NSTimeInterval kFlushTimeInterval = 2.0;

static NSString* MosaicDeviceModel(void) {
    struct utsname info;
    if (uname(&info) == 0) return [NSString stringWithUTF8String:info.machine];
    return UIDevice.currentDevice.model;
}

static NSString* MosaicHostVersion(void) {
    NSString* version = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
    return version.length > 0 ? version : @"?";
}

static id _Nullable MosaicNullableValue(NSDictionary* dictionary, NSString* key) {
    id value = dictionary[key];
    return value == nil || [value isKindOfClass:NSNull.class] ? nil : value;
}

static NSString* MosaicSafeLogComponent(NSString* value) {
    if (value.length == 0) return @"app";
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* result = [NSMutableString string];
    NSUInteger count = MIN(value.length, (NSUInteger)48);
    for (NSUInteger index = 0; index < count; ++index) {
        unichar character = [value characterAtIndex:index];
        if ([allowed characterIsMember:character]) [result appendFormat:@"%C", character];
        else [result appendString:@"-"];
    }
    return result.length > 0 ? result : @"app";
}

@implementation MOSAICLogSession

- (NSString*)shortRunID {
    if (self.logID.length <= 8) return self.logID ?: @"";
    return [self.logID substringToIndex:8].uppercaseString;
}

- (NSTimeInterval)duration {
    NSDate* end = self.endedAt ?: [NSDate date];
    return MAX(0.0, [end timeIntervalSinceDate:self.startedAt]);
}

- (NSString*)displayTitle {
    NSDateFormatter* formatter = [[NSDateFormatter alloc] init];
    formatter.dateStyle = NSDateFormatterShortStyle;
    formatter.timeStyle = NSDateFormatterMediumStyle;
    NSString* date = [formatter stringFromDate:self.startedAt];
    NSString* run = self.runNumber > 0
        ? [NSString stringWithFormat:@"Run #%ld", (long)self.runNumber]
        : [NSString stringWithFormat:@"Run %@", self.shortRunID];
    return self.crashed
        ? [NSString stringWithFormat:@"%@ · %@ · %@ (interrotta)", self.appName, run, date]
        : [NSString stringWithFormat:@"%@ · %@ · %@", self.appName, run, date];
}

@end

@interface MOSAICLogManager ()
@property(nonatomic, strong) NSMutableArray<MOSAICLogSession*>* mutableSessions;
@property(nonatomic, strong) NSMutableSet<NSString*>* activeLogIDs;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSFileHandle*>* activeHandles;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSNumber*>* lineCounts;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSDate*>* lastFlushDates;
@property(nonatomic, readwrite, copy) NSString* hostRunID;
@end

@implementation MOSAICLogManager

+ (instancetype)sharedManager {
    static MOSAICLogManager* shared = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ shared = [[MOSAICLogManager alloc] init]; });
    return shared;
}

- (instancetype)init {
    self = [super init];
    if (!self) return nil;

    _mutableSessions = [NSMutableArray array];
    _activeLogIDs = [NSMutableSet set];
    _activeHandles = [NSMutableDictionary dictionary];
    _lineCounts = [NSMutableDictionary dictionary];
    _lastFlushDates = [NSMutableDictionary dictionary];
    _hostRunID = NSUUID.UUID.UUIDString.lowercaseString;
    [self loadSessions];

    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(applicationDidEnterBackground:)
                                               name:UIApplicationDidEnterBackgroundNotification
                                             object:nil];
    return self;
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
    @synchronized (self) {
        [self closeAllActiveHandlesLocked];
    }
}

- (void)applicationDidEnterBackground:(NSNotification*)notification {
    (void)notification;
    [self flushActiveSessions];
}

#pragma mark - Persistence

- (NSURL*)logsDirectory {
    NSURL* documents = [NSFileManager.defaultManager URLsForDirectory:NSDocumentDirectory
                                                            inDomains:NSUserDomainMask].firstObject;
    NSURL* directory = [documents URLByAppendingPathComponent:@"Logs" isDirectory:YES];
    [NSFileManager.defaultManager createDirectoryAtURL:directory
                           withIntermediateDirectories:YES attributes:nil error:nil];
    return directory;
}

- (NSURL*)sessionsFileURL {
    return [self.logsDirectory URLByAppendingPathComponent:kSessionListFile];
}

- (NSString*)identityKeyForSession:(MOSAICLogSession*)session {
    return session.bundleIdentifier.length > 0 ? session.bundleIdentifier : session.appName;
}

- (void)backfillRunNumbersLocked {
    NSMutableDictionary<NSString*, NSNumber*>* counters = [NSMutableDictionary dictionary];
    for (MOSAICLogSession* session in [self.mutableSessions reverseObjectEnumerator]) {
        NSString* key = [self identityKeyForSession:session] ?: @"";
        NSInteger current = counters[key].integerValue;
        if (session.runNumber <= 0) session.runNumber = current + 1;
        counters[key] = @(MAX(current, session.runNumber));
    }
}

- (void)loadSessions {
    @synchronized (self) {
        NSDictionary* plist = [NSDictionary dictionaryWithContentsOfURL:self.sessionsFileURL];
        NSArray* stored = [plist[kSessionsKey] isKindOfClass:NSArray.class] ? plist[kSessionsKey] : @[];
        for (NSDictionary* dictionary in stored) {
            if (![dictionary isKindOfClass:NSDictionary.class]) continue;

            MOSAICLogSession* session = [[MOSAICLogSession alloc] init];
            session.logID = [dictionary[@"logID"] isKindOfClass:NSString.class]
                ? dictionary[@"logID"] : @"";
            session.appName = [dictionary[@"appName"] isKindOfClass:NSString.class]
                ? dictionary[@"appName"] : @"App";
            session.runNumber = [dictionary[@"runNumber"] integerValue];
            session.hostRunID = MosaicNullableValue(dictionary, @"hostRunID");
            session.logFileName = MosaicNullableValue(dictionary, @"logFileName");
            session.startedAt = [dictionary[@"startedAt"] isKindOfClass:NSDate.class]
                ? dictionary[@"startedAt"] : [NSDate date];
            session.endedAt = MosaicNullableValue(dictionary, @"endedAt");
            session.crashed = [dictionary[@"crashed"] boolValue];
            session.outcome = MosaicNullableValue(dictionary, @"outcome");
            session.appVersion = MosaicNullableValue(dictionary, @"appVersion");
            session.bundleIdentifier = MosaicNullableValue(dictionary, @"bundleIdentifier");
            session.architecture = MosaicNullableValue(dictionary, @"architecture");
            session.deviceModel = MosaicNullableValue(dictionary, @"deviceModel");
            session.systemVersion = MosaicNullableValue(dictionary, @"systemVersion");
            session.mosaicVersion = MosaicNullableValue(dictionary, @"mosaicVersion");
            if (session.logID.length > 0) [self.mutableSessions addObject:session];
        }
        [self backfillRunNumbersLocked];

        NSArray* active = [plist[kActiveSessionsKey] isKindOfClass:NSArray.class]
            ? plist[kActiveSessionsKey] : nil;
        if (active != nil) {
            for (id value in active) {
                if ([value isKindOfClass:NSString.class] && [value length] > 0) {
                    [self.activeLogIDs addObject:value];
                }
            }
        } else {
            NSString* legacyActive = [plist[kLegacyActiveKey] isKindOfClass:NSString.class]
                ? plist[kLegacyActiveKey] : nil;
            if (legacyActive.length > 0) [self.activeLogIDs addObject:legacyActive];
        }
    }
}

- (void)saveSessionsLocked {
    NSMutableArray* stored = [NSMutableArray arrayWithCapacity:self.mutableSessions.count];
    for (MOSAICLogSession* session in self.mutableSessions) {
        [stored addObject:@{
            @"logID" : session.logID ?: @"",
            @"appName" : session.appName ?: @"",
            @"runNumber" : @(session.runNumber),
            @"hostRunID" : session.hostRunID ?: [NSNull null],
            @"logFileName" : session.logFileName ?: [NSNull null],
            @"startedAt" : session.startedAt ?: [NSDate date],
            @"endedAt" : session.endedAt ?: [NSNull null],
            @"crashed" : @(session.crashed),
            @"outcome" : session.outcome ?: [NSNull null],
            @"appVersion" : session.appVersion ?: [NSNull null],
            @"bundleIdentifier" : session.bundleIdentifier ?: [NSNull null],
            @"architecture" : session.architecture ?: [NSNull null],
            @"deviceModel" : session.deviceModel ?: [NSNull null],
            @"systemVersion" : session.systemVersion ?: [NSNull null],
            @"mosaicVersion" : session.mosaicVersion ?: [NSNull null],
        }];
    }
    NSDictionary* plist = @{
        kSessionsKey : stored,
        kActiveSessionsKey : self.activeLogIDs.allObjects,
    };
    [plist writeToURL:self.sessionsFileURL atomically:YES];
}

#pragma mark - Session helpers

- (MOSAICLogSession* _Nullable)sessionForLogIDLocked:(NSString*)logID {
    for (MOSAICLogSession* session in self.mutableSessions) {
        if ([session.logID isEqualToString:logID]) return session;
    }
    return nil;
}

- (NSURL*)fileURLForSessionLocked:(MOSAICLogSession*)session {
    NSString* fileName = session.logFileName.length > 0
        ? session.logFileName
        : [NSString stringWithFormat:@"%@.log", session.logID];
    return [self.logsDirectory URLByAppendingPathComponent:fileName];
}

- (NSURL*)fileURLForLogIDLocked:(NSString*)logID {
    MOSAICLogSession* session = [self sessionForLogIDLocked:logID];
    if (session != nil) return [self fileURLForSessionLocked:session];
    return [self.logsDirectory URLByAppendingPathComponent:
        [NSString stringWithFormat:@"%@.log", logID]];
}

- (NSInteger)nextRunNumberForAppLocked:(NSString*)appName
                       bundleIdentifier:(NSString* _Nullable)bundleIdentifier {
    NSString* identity = bundleIdentifier.length > 0 ? bundleIdentifier : appName;
    NSInteger maximum = 0;
    for (MOSAICLogSession* session in self.mutableSessions) {
        if ([[self identityKeyForSession:session] isEqualToString:identity]) {
            maximum = MAX(maximum, session.runNumber);
        }
    }
    return maximum + 1;
}

- (NSString*)newLogFileNameForApp:(NSString*)appName
                        runNumber:(NSInteger)runNumber
                            logID:(NSString*)logID
                        startedAt:(NSDate*)startedAt {
    NSDateFormatter* formatter = [[NSDateFormatter alloc] init];
    formatter.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
    formatter.dateFormat = @"yyyyMMdd-HHmmss-SSS";
    NSString* stamp = [formatter stringFromDate:startedAt];
    NSString* shortID = logID.length > 8 ? [logID substringToIndex:8] : logID;
    return [NSString stringWithFormat:@"%@-run-%04ld-%@-%@.log",
        MosaicSafeLogComponent(appName), (long)runNumber, stamp, shortID.lowercaseString];
}

- (NSFileHandle* _Nullable)openHandleForSessionIDLocked:(NSString*)logID
                                               keepOpen:(BOOL)keepOpen {
    NSFileHandle* cached = self.activeHandles[logID];
    if (cached != nil) return cached;

    NSURL* fileURL = [self fileURLForLogIDLocked:logID];
    if (![NSFileManager.defaultManager fileExistsAtPath:fileURL.path] &&
        ![NSFileManager.defaultManager createFileAtPath:fileURL.path contents:nil attributes:nil]) {
        return nil;
    }

    NSFileHandle* handle = [NSFileHandle fileHandleForWritingToURL:fileURL error:nil];
    if (handle == nil) return nil;
    @try {
        [handle seekToEndOfFile];
    } @catch (__unused NSException* exception) {
        [handle closeFile];
        return nil;
    }
    if (keepOpen) self.activeHandles[logID] = handle;
    return handle;
}

- (void)closeAllActiveHandlesLocked {
    for (NSFileHandle* handle in self.activeHandles.allValues.copy) {
        @try {
            [handle synchronizeFile];
            [handle closeFile];
        } @catch (__unused NSException* exception) {
        }
    }
    [self.activeHandles removeAllObjects];
    [self.lineCounts removeAllObjects];
    [self.lastFlushDates removeAllObjects];
}

#pragma mark - Sessions

- (NSArray<MOSAICLogSession*>*)sessions {
    @synchronized (self) { return [self.mutableSessions copy]; }
}

- (NSInteger)crashCount {
    @synchronized (self) {
        NSInteger count = 0;
        for (MOSAICLogSession* session in self.mutableSessions) {
            if (session.crashed) count += 1;
        }
        return count;
    }
}

- (NSInteger)activeSessionCount {
    @synchronized (self) { return (NSInteger)self.activeLogIDs.count; }
}

- (NSString*)beginSessionForApp:(NSString*)appName
                     appVersion:(nullable NSString*)appVersion
               bundleIdentifier:(nullable NSString*)bundleIdentifier {
    __block MOSAICLogSession* created = nil;
    @synchronized (self) {
        NSString* normalizedName = appName.length > 0 ? appName : @"App";
        NSString* logID = NSUUID.UUID.UUIDString.lowercaseString;
        NSDate* startedAt = [NSDate date];
        NSInteger runNumber = [self nextRunNumberForAppLocked:normalizedName
                                             bundleIdentifier:bundleIdentifier];

        MOSAICLogSession* session = [[MOSAICLogSession alloc] init];
        session.logID = logID;
        session.appName = normalizedName;
        session.runNumber = runNumber;
        session.hostRunID = self.hostRunID;
        session.appVersion = appVersion;
        session.bundleIdentifier = bundleIdentifier;
        session.architecture = @"arm64";
        session.deviceModel = MosaicDeviceModel();
        session.systemVersion = UIDevice.currentDevice.systemVersion;
        session.mosaicVersion = MosaicHostVersion();
        session.startedAt = startedAt;
        session.logFileName = [self newLogFileNameForApp:normalizedName
                                               runNumber:runNumber
                                                   logID:logID
                                               startedAt:startedAt];

        NSURL* logURL = [self fileURLForSessionLocked:session];
        if ([NSFileManager.defaultManager fileExistsAtPath:logURL.path]) {
            session.logFileName = [NSString stringWithFormat:@"%@-%@.log",
                session.logFileName.stringByDeletingPathExtension,
                NSUUID.UUID.UUIDString.lowercaseString];
            logURL = [self fileURLForSessionLocked:session];
        }

        [self.mutableSessions insertObject:session atIndex:0];
        [self.activeLogIDs addObject:logID];
        [NSFileManager.defaultManager createFileAtPath:logURL.path contents:nil attributes:nil];
        [self openHandleForSessionIDLocked:logID keepOpen:YES];
        self.lineCounts[logID] = @0;
        self.lastFlushDates[logID] = startedAt;
        [self saveSessionsLocked];
        created = session;
    }

    [self appendLine:[NSString stringWithFormat:
        @"[Mosaic] Run #%ld avviata · run-id=%@ · host-run=%@",
        (long)created.runNumber, created.logID, created.hostRunID ?: @"—"]
          toSession:created.logID];
    [NSNotificationCenter.defaultCenter postNotificationName:MOSAICLogSessionDidBeginNotification
                                                      object:created];
    return created.logID;
}

- (void)appendLine:(NSString*)line toSession:(NSString*)logID {
    if (line.length == 0 || logID.length == 0) return;

    @synchronized (self) {
        BOOL active = [self.activeLogIDs containsObject:logID];
        NSFileHandle* handle = [self openHandleForSessionIDLocked:logID keepOpen:active];
        if (handle == nil) return;
        @try {
            NSData* data = [[line stringByAppendingString:@"\n"] dataUsingEncoding:NSUTF8StringEncoding];
            [handle writeData:data];
            if (!active) {
                [handle closeFile];
                return;
            }

            NSUInteger count = self.lineCounts[logID].unsignedIntegerValue + 1;
            self.lineCounts[logID] = @(count);
            NSDate* now = [NSDate date];
            NSDate* lastFlush = self.lastFlushDates[logID] ?: now;
            if (count % kFlushLineInterval == 0 ||
                [now timeIntervalSinceDate:lastFlush] >= kFlushTimeInterval) {
                [handle synchronizeFile];
                self.lastFlushDates[logID] = now;
            }
        } @catch (__unused NSException* exception) {
            @try { [handle closeFile]; } @catch (__unused NSException* ignored) {}
            [self.activeHandles removeObjectForKey:logID];
        }
    }
}

- (void)endSession:(NSString*)logID outcome:(nullable NSString*)outcome {
    __block MOSAICLogSession* ended = nil;
    @synchronized (self) {
        ended = [self sessionForLogIDLocked:logID];
        if (ended != nil) {
            ended.endedAt = [NSDate date];
            ended.outcome = outcome;
            ended.crashed = NO;
        }

        NSFileHandle* handle = self.activeHandles[logID];
        if (handle != nil) {
            @try {
                [handle synchronizeFile];
                [handle closeFile];
            } @catch (__unused NSException* exception) {
            }
        }
        [self.activeHandles removeObjectForKey:logID];
        [self.lineCounts removeObjectForKey:logID];
        [self.lastFlushDates removeObjectForKey:logID];
        [self.activeLogIDs removeObject:logID];
        [self saveSessionsLocked];
    }

    if (ended != nil) {
        [NSNotificationCenter.defaultCenter postNotificationName:MOSAICLogSessionDidEndNotification
                                                          object:ended];
    }
}

- (void)flushActiveSessions {
    @synchronized (self) {
        NSDate* now = [NSDate date];
        for (NSString* logID in self.activeHandles.allKeys.copy) {
            NSFileHandle* handle = self.activeHandles[logID];
            @try { [handle synchronizeFile]; }
            @catch (__unused NSException* exception) {}
            self.lastFlushDates[logID] = now;
        }
    }
}

- (void)reconcileIncompleteSessions {
    NSMutableArray<MOSAICLogSession*>* interrupted = [NSMutableArray array];
    @synchronized (self) {
        [self closeAllActiveHandlesLocked];
        [self.activeLogIDs removeAllObjects];

        NSDate* detectedAt = [NSDate date];
        for (MOSAICLogSession* session in self.mutableSessions) {
            if (session.endedAt != nil) continue;
            session.crashed = YES;
            session.outcome = @"Interruzione rilevata al riavvio dell'host";
            session.endedAt = detectedAt;
            [interrupted addObject:session];
        }
        if (interrupted.count > 0) [self saveSessionsLocked];
    }

    // Active IDs were cleared above, therefore these writes use short-lived
    // handles and cannot accidentally attach to a later run.
    for (MOSAICLogSession* session in interrupted) {
        [self appendLine:
            @"[Mosaic] La run precedente non ha registrato una terminazione; conservata come run interrotta."
              toSession:session.logID];
    }
}

#pragma mark - Contents / export

- (NSString*)contentsForSession:(MOSAICLogSession*)session {
    @synchronized (self) {
        NSURL* fileURL = [self fileURLForSessionLocked:session];
        NSString* content = [NSString stringWithContentsOfURL:fileURL
                                                     encoding:NSUTF8StringEncoding
                                                        error:nil];
        return content ?: @"(log vuoto)";
    }
}

- (nullable NSURL*)exportURLForSession:(MOSAICLogSession*)session {
    @synchronized (self) {
        NSString* safeName = MosaicSafeLogComponent(session.appName);
        NSString* fileName = [NSString stringWithFormat:@"%@-run-%04ld-%@.log",
            safeName, (long)session.runNumber, session.shortRunID.lowercaseString];
        NSURL* tempURL = [[NSURL fileURLWithPath:NSTemporaryDirectory()]
            URLByAppendingPathComponent:fileName];
        NSString* content = [self contentsForSession:session];
        [content writeToURL:tempURL atomically:YES encoding:NSUTF8StringEncoding error:nil];
        return tempURL;
    }
}

- (void)deleteSession:(MOSAICLogSession*)session {
    if (session == nil) return;
    @synchronized (self) {
        NSFileHandle* handle = self.activeHandles[session.logID];
        if (handle != nil) {
            @try { [handle closeFile]; } @catch (__unused NSException* exception) {}
        }
        [self.activeHandles removeObjectForKey:session.logID];
        [self.activeLogIDs removeObject:session.logID];
        [self.lineCounts removeObjectForKey:session.logID];
        [self.lastFlushDates removeObjectForKey:session.logID];
        [NSFileManager.defaultManager removeItemAtURL:[self fileURLForSessionLocked:session] error:nil];
        [self.mutableSessions removeObject:session];
        [self saveSessionsLocked];
    }
}

#pragma mark - Grouping / filtering

- (NSArray<NSString*>*)appNames {
    @synchronized (self) {
        NSMutableOrderedSet<NSString*>* names = [NSMutableOrderedSet orderedSet];
        for (MOSAICLogSession* session in self.mutableSessions) {
            if (session.appName.length > 0) [names addObject:session.appName];
        }
        return [[names array] sortedArrayUsingSelector:@selector(localizedCaseInsensitiveCompare:)];
    }
}

- (NSArray<MOSAICLogSession*>*)sessionsForApp:(NSString*)appName {
    @synchronized (self) {
        NSMutableArray<MOSAICLogSession*>* result = [NSMutableArray array];
        for (MOSAICLogSession* session in self.mutableSessions) {
            if ([session.appName isEqualToString:appName]) [result addObject:session];
        }
        return result;
    }
}

- (NSArray<NSString*>*)mosaicVersionsForApp:(NSString*)appName {
    @synchronized (self) {
        NSMutableOrderedSet<NSString*>* versions = [NSMutableOrderedSet orderedSet];
        for (MOSAICLogSession* session in self.mutableSessions) {
            if ([session.appName isEqualToString:appName] && session.mosaicVersion.length > 0) {
                [versions addObject:session.mosaicVersion];
            }
        }
        return versions.array;
    }
}

@end

NS_ASSUME_NONNULL_END
