/*
 * Mosaic — mobile run journal.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: append-only run metadata and console log persistence.
 * Changelog:
 * - 2026-08-27: serialize journal mutations and preserve append semantics.
 */
#import "MosaicLogManager.h"

#import <sys/utsname.h>
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

static NSString* const kSessionListFile = @"sessions.plist";
static NSString* const kActiveKey = @"active";
static NSString* const kSessionsKey = @"sessions";

static NSString* MosaicDeviceModel(void) {
    struct utsname info;
    if (uname(&info) == 0) {
        return [NSString stringWithUTF8String:info.machine];
    }
    return UIDevice.currentDevice.model;
}

static NSString* MosaicHostVersion(void) {
    NSString* version = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
    return version.length > 0 ? version : @"?";
}

static id MosaicNullableValue(NSDictionary* dictionary, NSString* key) {
    id value = dictionary[key];
    return [value isKindOfClass:NSNull.class] ? nil : value;
}

@implementation MOSAICLogSession

- (NSString*)displayTitle {
    NSDateFormatter* formatter = [[NSDateFormatter alloc] init];
    formatter.dateStyle = NSDateFormatterShortStyle;
    formatter.timeStyle = NSDateFormatterShortStyle;
    NSString* date = [formatter stringFromDate:self.startedAt];
    if (self.crashed) {
        return [NSString stringWithFormat:@"%@ — %@ (crash)", self.appName, date];
    }
    return [NSString stringWithFormat:@"%@ — %@", self.appName, date];
}

@end

@interface MOSAICLogManager ()
@property(nonatomic, strong) NSMutableArray<MOSAICLogSession*>* mutableSessions;
@property(nonatomic, copy, nullable) NSString* activeLogID;
@end

@implementation MOSAICLogManager

+ (instancetype)sharedManager {
    static MOSAICLogManager* shared = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        shared = [[MOSAICLogManager alloc] init];
    });
    return shared;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _mutableSessions = [NSMutableArray array];
        [self loadSessions];
    }
    return self;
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

- (void)loadSessions {
    @synchronized (self) {
    NSDictionary* plist = [NSDictionary dictionaryWithContentsOfURL:self.sessionsFileURL];
    NSArray* stored = plist[kSessionsKey];
    for (NSDictionary* dict in stored) {
        MOSAICLogSession* session = [[MOSAICLogSession alloc] init];
        session.logID = dict[@"logID"];
        session.appName = dict[@"appName"];
        session.startedAt = dict[@"startedAt"];
        session.endedAt = MosaicNullableValue(dict, @"endedAt");
        session.crashed = [dict[@"crashed"] boolValue];
        session.outcome = MosaicNullableValue(dict, @"outcome");
        session.appVersion = MosaicNullableValue(dict, @"appVersion");
        session.bundleIdentifier = MosaicNullableValue(dict, @"bundleIdentifier");
        session.architecture = MosaicNullableValue(dict, @"architecture");
        session.deviceModel = MosaicNullableValue(dict, @"deviceModel");
        session.systemVersion = MosaicNullableValue(dict, @"systemVersion");
        session.mosaicVersion = MosaicNullableValue(dict, @"mosaicVersion");
        if (session.logID.length > 0 && session.startedAt != nil) {
            [self.mutableSessions addObject:session];
        }
    }
    self.activeLogID = plist[kActiveKey];
    }
}

- (void)saveSessions {
    @synchronized (self) {
    NSMutableArray* stored = [NSMutableArray array];
    for (MOSAICLogSession* session in self.mutableSessions) {
        [stored addObject:@{
            @"logID" : session.logID ?: @"",
            @"appName" : session.appName ?: @"",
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
        kActiveKey : self.activeLogID ?: @"",
    };
    [plist writeToURL:self.sessionsFileURL atomically:YES];
    }
}

#pragma mark - Sessions

- (NSArray<MOSAICLogSession*>*)sessions {
    @synchronized (self) {
        return [self.mutableSessions copy];
    }
}

- (NSInteger)crashCount {
    @synchronized (self) {
    NSInteger count = 0;
    for (MOSAICLogSession* session in self.mutableSessions) {
        if (session.crashed) {
            count += 1;
        }
    }
    return count;
    }
}

- (NSString*)beginSessionForApp:(NSString*)appName
                     appVersion:(nullable NSString*)appVersion
               bundleIdentifier:(nullable NSString*)bundleIdentifier {
    @synchronized (self) {
    NSString* logID = [NSUUID UUID].UUIDString;
    MOSAICLogSession* session = [[MOSAICLogSession alloc] init];
    session.logID = logID;
    session.appName = appName;
    session.appVersion = appVersion;
    session.bundleIdentifier = bundleIdentifier;
    session.architecture = @"arm64";
    session.deviceModel = MosaicDeviceModel();
    session.systemVersion = UIDevice.currentDevice.systemVersion;
    session.mosaicVersion = MosaicHostVersion();
    session.startedAt = [NSDate date];
    [self.mutableSessions insertObject:session atIndex:0];
    self.activeLogID = logID;
    [self saveSessions];
    NSURL* logURL = [self.logsDirectory URLByAppendingPathComponent:
        [NSString stringWithFormat:@"%@.log", logID]];
    [NSFileManager.defaultManager createFileAtPath:logURL.path
                                           contents:nil
                                         attributes:nil];
    [self appendLine:@"[Mosaic] sessione avviata; log persistente attivo."
          toSession:logID];
    return logID;
    }
}

- (void)appendLine:(NSString*)line toSession:(NSString*)logID {
    @synchronized (self) {
    if (line.length == 0 || logID.length == 0) {
        return;
    }
    NSURL* fileURL = [self.logsDirectory URLByAppendingPathComponent:
        [NSString stringWithFormat:@"%@.log", logID]];
    if (![NSFileManager.defaultManager fileExistsAtPath:fileURL.path] &&
        ![NSFileManager.defaultManager createFileAtPath:fileURL.path
                                                contents:nil attributes:nil]) {
        return;
    }
    NSFileHandle* handle = [NSFileHandle fileHandleForWritingToURL:fileURL error:nil];
    if (handle == nil) return;
    @try {
        [handle seekToEndOfFile];
        [handle writeData:[[line stringByAppendingString:@"\n"]
            dataUsingEncoding:NSUTF8StringEncoding]];
        [handle synchronizeFile];
        [handle closeFile];
    } @catch (NSException* exception) {
        [handle closeFile];
    }
    }
}

- (void)endSession:(NSString*)logID outcome:(nullable NSString*)outcome {
    @synchronized (self) {
    for (MOSAICLogSession* session in self.mutableSessions) {
        if ([session.logID isEqualToString:logID]) {
            session.endedAt = [NSDate date];
            session.outcome = outcome;
            session.crashed = NO;
            break;
        }
    }
    if ([self.activeLogID isEqualToString:logID]) {
        self.activeLogID = nil;
    }
    [self saveSessions];
    }
}

- (void)reconcileIncompleteSessions {
    @synchronized (self) {
    BOOL changed = NO;
    for (MOSAICLogSession* session in self.mutableSessions) {
        if (session.endedAt == nil) {
            session.crashed = YES;
            session.outcome = @"Interruzione rilevata al riavvio dell'host";
            session.endedAt = [NSDate date];
            [self appendLine:
                @"[Mosaic] l'host è stato interrotto prima del completamento della run; sessione conservata per analisi."
                  toSession:session.logID];
            changed = YES;
        }
    }
    self.activeLogID = nil;
    if (changed) {
        [self saveSessions];
    }
    }
}

#pragma mark - Contents / export

- (NSString*)contentsForSession:(MOSAICLogSession*)session {
    @synchronized (self) {
    NSURL* fileURL = [self.logsDirectory URLByAppendingPathComponent:
        [NSString stringWithFormat:@"%@.log", session.logID]];
    NSString* content = [NSString stringWithContentsOfURL:fileURL
                                                 encoding:NSUTF8StringEncoding error:nil];
    return content ?: @"(log vuoto)";
    }
}

- (nullable NSURL*)exportURLForSession:(MOSAICLogSession*)session {
    @synchronized (self) {
    NSString* safeName = [session.appName
        stringByReplacingOccurrencesOfString:@"/" withString:@"-"];
    NSURL* tempURL = [NSURL fileURLWithPath:NSTemporaryDirectory()];
    tempURL = [tempURL URLByAppendingPathComponent:
        [NSString stringWithFormat:@"%@-%@.log", safeName, session.logID]];
    NSString* content = [self contentsForSession:session];
    [content writeToURL:tempURL atomically:YES encoding:NSUTF8StringEncoding error:nil];
    return tempURL;
    }
}

- (void)deleteSession:(MOSAICLogSession*)session {
    @synchronized (self) {
    NSURL* fileURL = [self.logsDirectory URLByAppendingPathComponent:
        [NSString stringWithFormat:@"%@.log", session.logID]];
    [NSFileManager.defaultManager removeItemAtURL:fileURL error:nil];
    [self.mutableSessions removeObject:session];
    [self saveSessions];
    }
}

#pragma mark - Grouping / filtering

- (NSArray<NSString*>*)appNames {
    @synchronized (self) {
    NSMutableOrderedSet* names = [NSMutableOrderedSet orderedSet];
    for (MOSAICLogSession* session in self.mutableSessions) {
        if (session.appName.length > 0) {
            [names addObject:session.appName];
        }
    }
    return [[names array] sortedArrayUsingSelector:@selector(localizedCaseInsensitiveCompare:)];
    }
}

- (NSArray<MOSAICLogSession*>*)sessionsForApp:(NSString*)appName {
    @synchronized (self) {
    NSMutableArray<MOSAICLogSession*>* result = [NSMutableArray array];
    for (MOSAICLogSession* session in self.mutableSessions) {
        if ([session.appName isEqualToString:appName]) {
            [result addObject:session];
        }
    }
    return result;
    }
}

- (NSArray<NSString*>*)mosaicVersionsForApp:(NSString*)appName {
    @synchronized (self) {
    NSMutableOrderedSet* versions = [NSMutableOrderedSet orderedSet];
    for (MOSAICLogSession* session in self.mutableSessions) {
        if ([session.appName isEqualToString:appName] && session.mosaicVersion.length > 0) {
            [versions addObject:session.mosaicVersion];
        }
    }
    return [versions array];
    }
}

@end

NS_ASSUME_NONNULL_END
