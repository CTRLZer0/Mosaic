/*
 * Mosaic — host diagnostics.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: persistent host health events, main-thread stall detection and
 *         lightweight diagnostic breadcrumbs.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#import "MosaicDiagnosticsManager.h"

#import "MosaicLogManager.h"

#import <UIKit/UIKit.h>
#import <mach/mach.h>

NS_ASSUME_NONNULL_BEGIN

NSNotificationName const MOSAICDiagnosticsDidChangeNotification =
    @"dev.mosaic.diagnostics.did-change";

static NSString* const kDiagnosticsFileName = @"events.plist";
static NSTimeInterval const kMainThreadStallThreshold = 4.0;
static NSTimeInterval const kHeartbeatInterval = 0.5;
static NSUInteger const kMaximumEvents = 100;
static NSUInteger const kMaximumBreadcrumbs = 64;

static NSUncaughtExceptionHandler* gPreviousExceptionHandler = NULL;

static NSString* MOSAICThermalStateName(NSProcessInfoThermalState state) {
    switch (state) {
        case NSProcessInfoThermalStateNominal: return @"Nominale";
        case NSProcessInfoThermalStateFair: return @"Moderato";
        case NSProcessInfoThermalStateSerious: return @"Serio";
        case NSProcessInfoThermalStateCritical: return @"Critico";
    }
    return @"Sconosciuto";
}

static uint64_t MOSAICResidentMemoryBytes(void) {
    mach_task_basic_info_data_t info = {};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    kern_return_t result = task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                                     (task_info_t)&info, &count);
    return result == KERN_SUCCESS ? (uint64_t)info.resident_size : 0;
}

@implementation MOSAICDiagnosticEvent
@end

@interface MOSAICDiagnosticsManager ()
@property(nonatomic, readwrite, copy) NSString* hostRunID;
@property(nonatomic, strong) NSMutableArray<MOSAICDiagnosticEvent*>* mutableEvents;
@property(nonatomic, strong) NSMutableArray<NSString*>* mutableBreadcrumbs;
@property(nonatomic, assign) BOOL monitoringStarted;
@property(nonatomic, assign) BOOL hangActive;
@property(nonatomic, assign) NSTimeInterval lastHeartbeatTimestamp;
@property(nonatomic, assign) NSTimeInterval lastMainThreadStallDuration;
@property(nonatomic) dispatch_source_t heartbeatTimer;
@property(nonatomic) dispatch_source_t watchdogTimer;
@property(nonatomic) dispatch_queue_t watchdogQueue;
@end

@implementation MOSAICDiagnosticsManager

+ (instancetype)sharedManager {
    static MOSAICDiagnosticsManager* shared = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ shared = [[MOSAICDiagnosticsManager alloc] init]; });
    return shared;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _mutableEvents = [NSMutableArray array];
        _mutableBreadcrumbs = [NSMutableArray array];
        _hostRunID = [MOSAICLogManager.sharedManager.hostRunID copy];
        _lastHeartbeatTimestamp = CFAbsoluteTimeGetCurrent();
        _watchdogQueue = dispatch_queue_create("dev.mosaic.diagnostics.watchdog",
                                               DISPATCH_QUEUE_SERIAL);
        [self loadEvents];
    }
    return self;
}

#pragma mark - Persistence

- (NSURL*)diagnosticsDirectory {
    NSURL* documents = [NSFileManager.defaultManager URLsForDirectory:NSDocumentDirectory
                                                            inDomains:NSUserDomainMask].firstObject;
    NSURL* directory = [documents URLByAppendingPathComponent:@"Diagnostics" isDirectory:YES];
    [NSFileManager.defaultManager createDirectoryAtURL:directory
                           withIntermediateDirectories:YES attributes:nil error:nil];
    return directory;
}

- (NSURL*)eventsFileURL {
    return [[self diagnosticsDirectory] URLByAppendingPathComponent:kDiagnosticsFileName];
}

- (void)loadEvents {
    @synchronized (self) {
        NSArray* stored = [NSArray arrayWithContentsOfURL:self.eventsFileURL];
        if (![stored isKindOfClass:NSArray.class]) return;
        for (NSDictionary* dictionary in stored) {
            if (![dictionary isKindOfClass:NSDictionary.class]) continue;
            MOSAICDiagnosticEvent* event = [[MOSAICDiagnosticEvent alloc] init];
            event.eventID = [dictionary[@"eventID"] isKindOfClass:NSString.class]
                ? dictionary[@"eventID"] : NSUUID.UUID.UUIDString;
            event.kind = [dictionary[@"kind"] isKindOfClass:NSString.class]
                ? dictionary[@"kind"] : @"diagnostic";
            event.title = [dictionary[@"title"] isKindOfClass:NSString.class]
                ? dictionary[@"title"] : @"Evento diagnostico";
            event.detail = [dictionary[@"detail"] isKindOfClass:NSString.class]
                ? dictionary[@"detail"] : @"";
            event.detectedAt = [dictionary[@"detectedAt"] isKindOfClass:NSDate.class]
                ? dictionary[@"detectedAt"] : [NSDate date];
            event.duration = [dictionary[@"duration"] doubleValue];
            event.severity = (MOSAICDiagnosticSeverity)[dictionary[@"severity"] integerValue];
            event.breadcrumbs = [dictionary[@"breadcrumbs"] isKindOfClass:NSArray.class]
                ? dictionary[@"breadcrumbs"] : @[];
            [self.mutableEvents addObject:event];
        }
    }
}

- (void)saveEventsLocked {
    NSMutableArray* stored = [NSMutableArray arrayWithCapacity:self.mutableEvents.count];
    for (MOSAICDiagnosticEvent* event in self.mutableEvents) {
        [stored addObject:@{
            @"eventID" : event.eventID ?: @"",
            @"kind" : event.kind ?: @"diagnostic",
            @"title" : event.title ?: @"Evento diagnostico",
            @"detail" : event.detail ?: @"",
            @"detectedAt" : event.detectedAt ?: [NSDate date],
            @"duration" : @(event.duration),
            @"severity" : @(event.severity),
            @"breadcrumbs" : event.breadcrumbs ?: @[],
        }];
    }
    [stored writeToURL:self.eventsFileURL atomically:YES];
}

#pragma mark - State

- (NSArray<MOSAICDiagnosticEvent*>*)events {
    @synchronized (self) { return [self.mutableEvents copy]; }
}

- (NSArray<NSString*>*)recentBreadcrumbs {
    @synchronized (self) { return [self.mutableBreadcrumbs copy]; }
}

- (NSTimeInterval)mainThreadHeartbeatAge {
    @synchronized (self) {
        return MAX(0.0, CFAbsoluteTimeGetCurrent() - self.lastHeartbeatTimestamp);
    }
}

- (BOOL)mainThreadResponsive {
    return self.mainThreadHeartbeatAge < kMainThreadStallThreshold;
}

#pragma mark - Monitoring

- (void)startMonitoring {
    @synchronized (self) {
        if (self.monitoringStarted) return;
        self.monitoringStarted = YES;
        self.lastHeartbeatTimestamp = CFAbsoluteTimeGetCurrent();
    }

    gPreviousExceptionHandler = NSGetUncaughtExceptionHandler();
    NSSetUncaughtExceptionHandler(&MOSAICDiagnosticsUncaughtExceptionHandler);

    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(memoryWarning:)
                                               name:UIApplicationDidReceiveMemoryWarningNotification
                                             object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(didEnterBackground:)
                                               name:UIApplicationDidEnterBackgroundNotification
                                             object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(willEnterForeground:)
                                               name:UIApplicationWillEnterForegroundNotification
                                             object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(thermalStateChanged:)
                                               name:NSProcessInfoThermalStateDidChangeNotification
                                             object:NSProcessInfo.processInfo];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(logSessionBegan:)
                                               name:MOSAICLogSessionDidBeginNotification
                                             object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(logSessionEnded:)
                                               name:MOSAICLogSessionDidEndNotification
                                             object:nil];

    self.heartbeatTimer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0,
                                                 dispatch_get_main_queue());
    dispatch_source_set_timer(self.heartbeatTimer, dispatch_time(DISPATCH_TIME_NOW, 0),
                              (uint64_t)(kHeartbeatInterval * NSEC_PER_SEC),
                              (uint64_t)(0.05 * NSEC_PER_SEC));
    __weak __typeof__(self) weakSelf = self;
    dispatch_source_set_event_handler(self.heartbeatTimer, ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) return;
        BOOL recovered = NO;
        NSTimeInterval previousAge = 0.0;
        @synchronized (self) {
            previousAge = MAX(0.0, CFAbsoluteTimeGetCurrent() - self.lastHeartbeatTimestamp);
            recovered = self.hangActive;
            self.lastHeartbeatTimestamp = CFAbsoluteTimeGetCurrent();
            self.hangActive = NO;
        }
        if (recovered) {
            [self recordBreadcrumb:[NSString stringWithFormat:
                @"Main thread nuovamente responsivo dopo almeno %.1fs", previousAge]];
        }
    });
    dispatch_resume(self.heartbeatTimer);

    self.watchdogTimer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0,
                                                self.watchdogQueue);
    dispatch_source_set_timer(self.watchdogTimer,
                              dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1.0 * NSEC_PER_SEC)),
                              (uint64_t)(1.0 * NSEC_PER_SEC),
                              (uint64_t)(0.1 * NSEC_PER_SEC));
    dispatch_source_set_event_handler(self.watchdogTimer, ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self != nil) [self watchdogTick];
    });
    dispatch_resume(self.watchdogTimer);

    [self recordBreadcrumb:[NSString stringWithFormat:@"Monitor diagnostico avviato · host-run=%@",
                            self.hostRunID]];
}

- (void)watchdogTick {
    NSTimeInterval age = 0.0;
    BOOL shouldRecord = NO;
    @synchronized (self) {
        age = MAX(0.0, CFAbsoluteTimeGetCurrent() - self.lastHeartbeatTimestamp);
        if (age >= kMainThreadStallThreshold && !self.hangActive) {
            self.hangActive = YES;
            self.lastMainThreadStallDuration = age;
            shouldRecord = YES;
        } else if (self.hangActive) {
            self.lastMainThreadStallDuration = MAX(self.lastMainThreadStallDuration, age);
        }
    }
    if (!shouldRecord) return;

    NSString* detail = [NSString stringWithFormat:
        @"Il watchdog non ha ricevuto heartbeat dalla main thread per almeno %.1f secondi. "
         "Questo indica un blocco della UI, una attesa sincrona o lavoro eccessivo sulla main thread; "
         "non implica necessariamente un crash del processo.", age];
    [self recordEventKind:@"main-thread-stall"
                   title:@"Mosaic non rispondeva"
                  detail:detail
                severity:MOSAICDiagnosticSeverityCritical
                duration:age];
}

#pragma mark - Inputs

- (void)recordBreadcrumb:(NSString*)breadcrumb {
    if (breadcrumb.length == 0) return;
    NSDateFormatter* formatter = [[NSDateFormatter alloc] init];
    formatter.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
    formatter.dateFormat = @"HH:mm:ss.SSS";
    NSString* line = [NSString stringWithFormat:@"%@  %@",
                      [formatter stringFromDate:[NSDate date]], breadcrumb];
    @synchronized (self) {
        [self.mutableBreadcrumbs addObject:line];
        if (self.mutableBreadcrumbs.count > kMaximumBreadcrumbs) {
            NSRange excess = NSMakeRange(0, self.mutableBreadcrumbs.count - kMaximumBreadcrumbs);
            [self.mutableBreadcrumbs removeObjectsInRange:excess];
        }
    }
}

- (void)recordEventKind:(NSString*)kind
                  title:(NSString*)title
                 detail:(NSString*)detail
               severity:(MOSAICDiagnosticSeverity)severity
               duration:(NSTimeInterval)duration {
    MOSAICDiagnosticEvent* event = [[MOSAICDiagnosticEvent alloc] init];
    event.eventID = NSUUID.UUID.UUIDString.lowercaseString;
    event.kind = kind;
    event.title = title;
    event.detail = detail;
    event.detectedAt = [NSDate date];
    event.duration = MAX(0.0, duration);
    event.severity = severity;
    event.breadcrumbs = self.recentBreadcrumbs;

    @synchronized (self) {
        [self.mutableEvents insertObject:event atIndex:0];
        if (self.mutableEvents.count > kMaximumEvents) {
            [self.mutableEvents removeObjectsInRange:
                NSMakeRange(kMaximumEvents, self.mutableEvents.count - kMaximumEvents)];
        }
        [self saveEventsLocked];
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSNotificationCenter.defaultCenter postNotificationName:MOSAICDiagnosticsDidChangeNotification
                                                          object:self];
    });
}

- (void)memoryWarning:(NSNotification*)notification {
    (void)notification;
    uint64_t resident = MOSAICResidentMemoryBytes();
    NSString* detail = [NSString stringWithFormat:@"iOS ha inviato un memory warning. RSS Mosaic: %.1f MiB.",
                        (double)resident / (1024.0 * 1024.0)];
    [self recordBreadcrumb:detail];
    [self recordEventKind:@"memory-pressure" title:@"Pressione memoria"
                   detail:detail severity:MOSAICDiagnosticSeverityWarning duration:0.0];
}

- (void)didEnterBackground:(NSNotification*)notification {
    (void)notification;
    [self recordBreadcrumb:@"Mosaic è entrato in background"];
}

- (void)willEnterForeground:(NSNotification*)notification {
    (void)notification;
    [self recordBreadcrumb:@"Mosaic sta tornando in foreground"];
}

- (void)thermalStateChanged:(NSNotification*)notification {
    (void)notification;
    NSString* state = MOSAICThermalStateName(NSProcessInfo.processInfo.thermalState);
    [self recordBreadcrumb:[NSString stringWithFormat:@"Stato termico: %@", state]];
    if (NSProcessInfo.processInfo.thermalState >= NSProcessInfoThermalStateSerious) {
        [self recordEventKind:@"thermal-pressure"
                       title:@"Pressione termica"
                      detail:[NSString stringWithFormat:@"Lo stato termico del dispositivo è %@.", state]
                    severity:MOSAICDiagnosticSeverityWarning
                    duration:0.0];
    }
}

- (void)logSessionBegan:(NSNotification*)notification {
    MOSAICLogSession* session = [notification.object isKindOfClass:MOSAICLogSession.class]
        ? notification.object : nil;
    if (session == nil) return;
    [self recordBreadcrumb:[NSString stringWithFormat:@"%@ · Run #%ld iniziata · %@",
                            session.appName, (long)session.runNumber, session.shortRunID]];
}

- (void)logSessionEnded:(NSNotification*)notification {
    MOSAICLogSession* session = [notification.object isKindOfClass:MOSAICLogSession.class]
        ? notification.object : nil;
    if (session == nil) return;
    [self recordBreadcrumb:[NSString stringWithFormat:@"%@ · Run #%ld terminata · %@",
                            session.appName, (long)session.runNumber,
                            session.outcome ?: @"senza esito"]];
}

- (void)recordUncaughtException:(NSException*)exception {
    NSString* stack = [exception.callStackSymbols componentsJoinedByString:@"\n"] ?: @"";
    NSString* detail = [NSString stringWithFormat:@"%@\n%@\n\n%@",
                        exception.name ?: @"NSException",
                        exception.reason ?: @"Nessuna reason disponibile",
                        stack];
    [self recordEventKind:@"uncaught-exception"
                   title:@"Eccezione non gestita"
                  detail:detail
                severity:MOSAICDiagnosticSeverityCritical
                duration:0.0];
}

#pragma mark - User actions

- (void)clearEvents {
    @synchronized (self) {
        [self.mutableEvents removeAllObjects];
        [self saveEventsLocked];
    }
    [NSNotificationCenter.defaultCenter postNotificationName:MOSAICDiagnosticsDidChangeNotification
                                                      object:self];
}

- (nullable NSURL*)exportDiagnosticsURL {
    NSMutableString* text = [NSMutableString string];
    uint64_t resident = MOSAICResidentMemoryBytes();
    [text appendFormat:@"Mosaic Diagnostics\n==================\n"];
    [text appendFormat:@"Host run: %@\n", self.hostRunID];
    [text appendFormat:@"Mosaic: %@ (%@)\n",
        [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"?",
        [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleVersion"] ?: @"?"];
    [text appendFormat:@"System: %@\n", UIDevice.currentDevice.systemVersion];
    [text appendFormat:@"Thermal: %@\n", MOSAICThermalStateName(NSProcessInfo.processInfo.thermalState)];
    [text appendFormat:@"Resident memory: %.1f MiB\n", (double)resident / (1024.0 * 1024.0)];
    [text appendFormat:@"Main thread heartbeat age: %.2fs\n", self.mainThreadHeartbeatAge];
    [text appendFormat:@"Guest runs: %lu, crashes/interrupted: %ld, active: %ld\n\n",
        (unsigned long)MOSAICLogManager.sharedManager.sessions.count,
        (long)MOSAICLogManager.sharedManager.crashCount,
        (long)MOSAICLogManager.sharedManager.activeSessionCount];

    [text appendString:@"Recent breadcrumbs\n------------------\n"];
    for (NSString* breadcrumb in self.recentBreadcrumbs) [text appendFormat:@"%@\n", breadcrumb];
    [text appendString:@"\nDiagnostic events\n-----------------\n"];
    for (MOSAICDiagnosticEvent* event in self.events) {
        [text appendFormat:@"%@ · %@ · %@\n%@\n",
            event.detectedAt, event.kind, event.title, event.detail];
        if (event.duration > 0.0) [text appendFormat:@"Duration observed: %.2fs\n", event.duration];
        [text appendString:@"Context:\n"];
        for (NSString* breadcrumb in event.breadcrumbs) [text appendFormat:@"  %@\n", breadcrumb];
        [text appendString:@"\n"];
    }

    NSURL* output = [[NSURL fileURLWithPath:NSTemporaryDirectory()]
        URLByAppendingPathComponent:[NSString stringWithFormat:@"mosaic-diagnostics-%@.txt",
                                      self.hostRunID]];
    NSError* error = nil;
    if (![text writeToURL:output atomically:YES encoding:NSUTF8StringEncoding error:&error]) return nil;
    return output;
}

@end

static void MOSAICDiagnosticsUncaughtExceptionHandler(NSException* exception) {
    [MOSAICDiagnosticsManager.sharedManager recordUncaughtException:exception];
    if (gPreviousExceptionHandler != NULL &&
        gPreviousExceptionHandler != MOSAICDiagnosticsUncaughtExceptionHandler) {
        gPreviousExceptionHandler(exception);
    }
}

NS_ASSUME_NONNULL_END
