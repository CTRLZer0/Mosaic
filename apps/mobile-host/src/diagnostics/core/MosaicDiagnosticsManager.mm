/*
 * Mosaic — host diagnostics.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: persistent host health events, main-thread stall detection and
 *         lightweight diagnostic breadcrumbs.
 * Changelog:
 * - 2026-08-29: gate hang detection to foreground-active state and record UI-controller context.
 * - 2026-08-29: harden exception capture and watchdog state transitions.
 * - 2026-08-29: initial implementation.
 */
#import "MosaicDiagnosticsManager.h"

#import "MosaicLogManager.h"

#import <UIKit/UIKit.h>
#import <mach/mach.h>
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

NSNotificationName const MOSAICDiagnosticsDidChangeNotification =
    @"dev.mosaic.diagnostics.did-change";

static NSString* const kDiagnosticsFileName = @"events.plist";
static NSTimeInterval const kMainThreadStallThreshold = 4.0;
static NSTimeInterval const kHeartbeatInterval = 0.5;
static NSUInteger const kMaximumEvents = 100;
static NSUInteger const kMaximumBreadcrumbs = 64;

static NSUncaughtExceptionHandler* gPreviousExceptionHandler = NULL;
static void MOSAICDiagnosticsUncaughtExceptionHandler(NSException* exception);

static NSString* MOSAICThermalStateName(NSProcessInfoThermalState state) {
    switch (state) {
        case NSProcessInfoThermalStateNominal: return MOSAICL(@"diagnostics.thermal.nominal");
        case NSProcessInfoThermalStateFair: return MOSAICL(@"diagnostics.thermal.fair");
        case NSProcessInfoThermalStateSerious: return MOSAICL(@"diagnostics.thermal.serious");
        case NSProcessInfoThermalStateCritical: return MOSAICL(@"diagnostics.thermal.critical");
    }
    return MOSAICL(@"diagnostics.thermal.unknown");
}

static uint64_t MOSAICResidentMemoryBytes(void) {
    mach_task_basic_info_data_t info = {};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    kern_return_t result = task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                                     (task_info_t)&info, &count);
    return result == KERN_SUCCESS ? (uint64_t)info.resident_size : 0;
}

static UIViewController* _Nullable MOSAICTopViewController(UIViewController* _Nullable controller) {
    UIViewController* current = controller;
    while (current != nil) {
        UIViewController* next = nil;
        if (current.presentedViewController != nil && !current.presentedViewController.isBeingDismissed) {
            next = current.presentedViewController;
        } else if ([current isKindOfClass:UINavigationController.class]) {
            next = ((UINavigationController*)current).visibleViewController;
        } else if ([current isKindOfClass:UITabBarController.class]) {
            next = ((UITabBarController*)current).selectedViewController;
        } else if ([current isKindOfClass:UISplitViewController.class]) {
            next = ((UISplitViewController*)current).viewControllers.lastObject;
        }
        if (next == nil || next == current) break;
        current = next;
    }
    return current;
}

@implementation MOSAICDiagnosticEvent
@end

@interface MOSAICDiagnosticsManager ()
@property(nonatomic, readwrite, copy) NSString* hostRunID;
@property(nonatomic, strong) NSMutableArray<MOSAICDiagnosticEvent*>* mutableEvents;
@property(nonatomic, strong) NSMutableArray<NSString*>* mutableBreadcrumbs;
@property(nonatomic, assign) BOOL monitoringStarted;
@property(nonatomic, assign) BOOL monitoringForeground;
@property(nonatomic, assign) BOOL hangActive;
@property(nonatomic, assign) NSTimeInterval lastHeartbeatTimestamp;
@property(nonatomic, assign) NSTimeInterval lastMainThreadStallDuration;
@property(nonatomic, copy, nullable) NSString* lastVisibleControllerName;
@property(nonatomic) dispatch_source_t heartbeatTimer;
@property(nonatomic) dispatch_source_t watchdogTimer;
@property(nonatomic) dispatch_queue_t watchdogQueue;
- (void)recordUncaughtException:(NSException*)exception;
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
    if (!self) return nil;

    _mutableEvents = [NSMutableArray array];
    _mutableBreadcrumbs = [NSMutableArray array];
    _hostRunID = [MOSAICLogManager.sharedManager.hostRunID copy];
    _lastHeartbeatTimestamp = CFAbsoluteTimeGetCurrent();
    _watchdogQueue = dispatch_queue_create("dev.mosaic.diagnostics.watchdog",
                                           DISPATCH_QUEUE_SERIAL);
    [self loadEvents];
    return self;
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
    if (self.heartbeatTimer != nil) dispatch_source_cancel(self.heartbeatTimer);
    if (self.watchdogTimer != nil) dispatch_source_cancel(self.watchdogTimer);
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
                ? dictionary[@"eventID"] : NSUUID.UUID.UUIDString.lowercaseString;
            event.kind = [dictionary[@"kind"] isKindOfClass:NSString.class]
                ? dictionary[@"kind"] : @"diagnostic";
            event.title = [dictionary[@"title"] isKindOfClass:NSString.class]
                ? dictionary[@"title"] : MOSAICL(@"diagnostics.event_fallback");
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
            @"title" : event.title ?: MOSAICL(@"diagnostics.event_fallback"),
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
    @synchronized (self) {
        if (!self.monitoringForeground) return YES;
        return MAX(0.0, CFAbsoluteTimeGetCurrent() - self.lastHeartbeatTimestamp) <
            kMainThreadStallThreshold;
    }
}

#pragma mark - Monitoring

- (void)startMonitoring {
    @synchronized (self) {
        if (self.monitoringStarted) return;
        self.monitoringStarted = YES;
        self.monitoringForeground = NO;
        self.lastHeartbeatTimestamp = CFAbsoluteTimeGetCurrent();
    }

    gPreviousExceptionHandler = NSGetUncaughtExceptionHandler();
    NSSetUncaughtExceptionHandler(&MOSAICDiagnosticsUncaughtExceptionHandler);

    NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
    [center addObserver:self selector:@selector(applicationDidBecomeActive:)
                   name:UIApplicationDidBecomeActiveNotification object:nil];
    [center addObserver:self selector:@selector(applicationWillResignActive:)
                   name:UIApplicationWillResignActiveNotification object:nil];
    [center addObserver:self selector:@selector(applicationDidEnterBackground:)
                   name:UIApplicationDidEnterBackgroundNotification object:nil];
    [center addObserver:self selector:@selector(memoryWarning:)
                   name:UIApplicationDidReceiveMemoryWarningNotification object:nil];
    [center addObserver:self selector:@selector(thermalStateChanged:)
                   name:NSProcessInfoThermalStateDidChangeNotification
                 object:NSProcessInfo.processInfo];
    [center addObserver:self selector:@selector(logSessionBegan:)
                   name:MOSAICLogSessionDidBeginNotification object:nil];
    [center addObserver:self selector:@selector(logSessionEnded:)
                   name:MOSAICLogSessionDidEndNotification object:nil];

    __weak __typeof__(self) weakSelf = self;
    self.heartbeatTimer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0,
                                                 dispatch_get_main_queue());
    dispatch_source_set_timer(self.heartbeatTimer, dispatch_time(DISPATCH_TIME_NOW, 0),
                              (uint64_t)(kHeartbeatInterval * NSEC_PER_SEC),
                              (uint64_t)(0.05 * NSEC_PER_SEC));
    dispatch_source_set_event_handler(self.heartbeatTimer, ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self != nil) [self mainThreadHeartbeat];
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

    [self recordBreadcrumb:[NSString stringWithFormat:@"Monitor diagnostico pronto · host-run=%@",
                            self.hostRunID]];
}

- (void)mainThreadHeartbeat {
    BOOL recovered = NO;
    NSTimeInterval previousAge = 0.0;
    BOOL foreground = NO;
    @synchronized (self) {
        foreground = self.monitoringForeground;
        previousAge = MAX(0.0, CFAbsoluteTimeGetCurrent() - self.lastHeartbeatTimestamp);
        recovered = foreground && self.hangActive;
        self.lastHeartbeatTimestamp = CFAbsoluteTimeGetCurrent();
        self.hangActive = NO;
        if (recovered) self.lastMainThreadStallDuration = previousAge;
    }

    if (foreground) [self captureVisibleControllerBreadcrumbIfNeeded];
    if (!recovered) return;

    [self recordBreadcrumb:[NSString stringWithFormat:
        @"Main thread nuovamente responsiva dopo %.1fs", previousAge]];
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(self.watchdogQueue, ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self != nil) [self finalizeLatestHangDuration:previousAge];
    });
}

- (void)captureVisibleControllerBreadcrumbIfNeeded {
    UIWindow* selectedWindow = nil;
    for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
        if (![scene isKindOfClass:UIWindowScene.class]) continue;
        if (scene.activationState != UISceneActivationStateForegroundActive &&
            scene.activationState != UISceneActivationStateForegroundInactive) continue;
        UIWindowScene* windowScene = (UIWindowScene*)scene;
        for (UIWindow* window in windowScene.windows) {
            if (window.isKeyWindow) {
                selectedWindow = window;
                break;
            }
            if (selectedWindow == nil && !window.hidden && window.alpha > 0.01) selectedWindow = window;
        }
        if (selectedWindow.isKeyWindow) break;
    }

    UIViewController* top = MOSAICTopViewController(selectedWindow.rootViewController);
    NSString* name = top != nil ? NSStringFromClass(top.class) : nil;
    if (name.length == 0 || [name isEqualToString:self.lastVisibleControllerName]) return;
    self.lastVisibleControllerName = name;
    [self recordBreadcrumb:[NSString stringWithFormat:@"UI visibile: %@", name]];
}

- (void)watchdogTick {
    NSTimeInterval age = 0.0;
    BOOL shouldRecord = NO;
    @synchronized (self) {
        if (!self.monitoringForeground) return;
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
         "Possibili cause: attesa sincrona, deadlock, I/O bloccante o lavoro eccessivo sulla main thread. "
         "Il processo era ancora vivo abbastanza da permettere al watchdog separato di registrare l'evento.", age];
    [self recordEventKind:@"main-thread-stall"
                   title:MOSAICL(@"diagnostics.runtime.mosaic_was_not_responding")
                  detail:detail
                severity:MOSAICDiagnosticSeverityCritical
                duration:age];
}

- (void)finalizeLatestHangDuration:(NSTimeInterval)duration {
    @synchronized (self) {
        for (MOSAICDiagnosticEvent* event in self.mutableEvents) {
            if (![event.kind isEqualToString:@"main-thread-stall"]) continue;
            event.duration = MAX(event.duration, duration);
            [self saveEventsLocked];
            break;
        }
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSNotificationCenter.defaultCenter postNotificationName:MOSAICDiagnosticsDidChangeNotification
                                                          object:self];
    });
}

#pragma mark - Event recording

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
            [self.mutableBreadcrumbs removeObjectsInRange:
                NSMakeRange(0, self.mutableBreadcrumbs.count - kMaximumBreadcrumbs)];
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

- (void)applicationDidBecomeActive:(NSNotification*)notification {
    (void)notification;
    @synchronized (self) {
        self.monitoringForeground = YES;
        self.hangActive = NO;
        self.lastHeartbeatTimestamp = CFAbsoluteTimeGetCurrent();
    }
    [self recordBreadcrumb:@"Mosaic è attivo in foreground"];
    [self captureVisibleControllerBreadcrumbIfNeeded];
}

- (void)applicationWillResignActive:(NSNotification*)notification {
    (void)notification;
    @synchronized (self) {
        self.monitoringForeground = NO;
        self.hangActive = NO;
        self.lastHeartbeatTimestamp = CFAbsoluteTimeGetCurrent();
    }
    [self recordBreadcrumb:@"Mosaic sta lasciando lo stato attivo"];
}

- (void)applicationDidEnterBackground:(NSNotification*)notification {
    (void)notification;
    [MOSAICLogManager.sharedManager flushActiveSessions];
    [self recordBreadcrumb:@"Log attivi sincronizzati in background"];
}

- (void)memoryWarning:(NSNotification*)notification {
    (void)notification;
    uint64_t resident = MOSAICResidentMemoryBytes();
    NSString* detail = [NSString stringWithFormat:
        @"iOS ha inviato un memory warning. RSS Mosaic al momento della notifica: %.1f MiB.",
        (double)resident / (1024.0 * 1024.0)];
    [self recordBreadcrumb:detail];
    [self recordEventKind:@"memory-pressure" title:MOSAICL(@"diagnostics.runtime.memory_pressure")
                   detail:detail severity:MOSAICDiagnosticSeverityWarning duration:0.0];
}

- (void)thermalStateChanged:(NSNotification*)notification {
    (void)notification;
    NSString* state = MOSAICThermalStateName(NSProcessInfo.processInfo.thermalState);
    [self recordBreadcrumb:[NSString stringWithFormat:@"Stato termico: %@", state]];
    if (NSProcessInfo.processInfo.thermalState >= NSProcessInfoThermalStateSerious) {
        [self recordEventKind:@"thermal-pressure"
                       title:MOSAICL(@"diagnostics.runtime.thermal_pressure")
                      detail:[NSString stringWithFormat:@"The device thermal state is %@.", state]
                    severity:MOSAICDiagnosticSeverityWarning duration:0.0];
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
    [self recordEventKind:@"uncaught-exception" title:MOSAICL(@"diagnostics.runtime.unhandled_exception")
                   detail:detail severity:MOSAICDiagnosticSeverityCritical duration:0.0];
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
    NSString* version = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"?";
    NSString* build = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleVersion"] ?: @"?";

    [text appendString:@"Mosaic Diagnostics\n==================\n"];
    [text appendFormat:@"Host run: %@\n", self.hostRunID];
    [text appendFormat:@"Mosaic: %@ (%@)\n", version, build];
    [text appendFormat:@"System: %@\n", UIDevice.currentDevice.systemVersion];
    [text appendFormat:@"Thermal: %@\n", MOSAICThermalStateName(NSProcessInfo.processInfo.thermalState)];
    [text appendFormat:@"Resident memory: %.1f MiB\n", (double)resident / (1024.0 * 1024.0)];
    [text appendFormat:@"Main thread heartbeat age: %.2fs\n", self.mainThreadHeartbeatAge];
    [text appendFormat:@"Guest runs: %lu · interrupted: %ld · active: %ld\n\n",
        (unsigned long)MOSAICLogManager.sharedManager.sessions.count,
        (long)MOSAICLogManager.sharedManager.crashCount,
        (long)MOSAICLogManager.sharedManager.activeSessionCount];

    [text appendString:@"Recent breadcrumbs\n------------------\n"];
    for (NSString* breadcrumb in self.recentBreadcrumbs) [text appendFormat:@"%@\n", breadcrumb];

    [text appendString:@"\nDiagnostic events\n-----------------\n"];
    for (MOSAICDiagnosticEvent* event in self.events) {
        [text appendFormat:@"%@ · %@ · %@\n%@\n", event.detectedAt, event.kind,
                           event.title, event.detail];
        if (event.duration > 0.0) [text appendFormat:@"Observed duration: %.2fs\n", event.duration];
        [text appendString:@"Context:\n"];
        for (NSString* breadcrumb in event.breadcrumbs) [text appendFormat:@"  %@\n", breadcrumb];
        [text appendString:@"\n"];
    }

    NSURL* output = [[NSURL fileURLWithPath:NSTemporaryDirectory()]
        URLByAppendingPathComponent:[NSString stringWithFormat:@"mosaic-diagnostics-%@.txt",
                                      self.hostRunID]];
    NSError* error = nil;
    return [text writeToURL:output atomically:YES encoding:NSUTF8StringEncoding error:&error]
        ? output : nil;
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
