/*
 * Mosaic — runner resource manager.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: adaptive admission, heartbeat accounting and generation-bound LRU eviction.
 * Changelog:
 * - 2026-08-29: preserve scene focus ownership while a reservation is still pending.
 * - 2026-08-29: track independent scene focus owners for correct multi-display LRU.
 * - 2026-08-29: initial implementation.
 */
#import "MosaicRunnerResourceManager.h"

#import <UIKit/UIKit.h>

#import "MosaicGuestConsoleController.h"
#import "MosaicLaunch.h"
#import "MosaicRunnerSlotCoordinator.h"
#import "MosaicRunnerTransport.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

NSNotificationName const MOSAICRunnerResourceStateDidChangeNotification =
    @"MOSAICRunnerResourceStateDidChangeNotification";

static NSString* const kMosaicLegacyFocusOwner = @"process.legacy-focus";

static NSError* MOSAICRunnerResourceError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.runner.resources"
                               code:code
                           userInfo:@{NSLocalizedDescriptionKey : message ?: MOSAICL(@"errors.runner_resource")}];
}

@interface MOSAICRunnerResourceReservation ()
@property(nonatomic, readwrite, copy) NSString* token;
@property(nonatomic, readwrite, copy) NSString* appKey;
@property(nonatomic, weak, nullable) MosaicGuestConsoleController* controller;
@end

@implementation MOSAICRunnerResourceReservation
@end

@interface MOSAICRunnerResourceSession : NSObject
@property(nonatomic, strong) MOSAICRunnerResourceReservation* reservation;
@property(nonatomic, weak, nullable) MosaicGuestConsoleController* controller;
@property(nonatomic, copy) NSString* inputKey;
@property(nonatomic, strong) NSDate* lastFocusDate;
@property(nonatomic, assign) NSUInteger rssMB;
@property(nonatomic, assign) NSUInteger availableMB;
@property(nonatomic, assign) BOOL evictionRequested;
@end
@implementation MOSAICRunnerResourceSession
@end

@interface MOSAICRunnerResourceManager ()
@property(nonatomic, strong) dispatch_queue_t queue;
@property(nonatomic, strong) NSMutableDictionary<NSString*, MOSAICRunnerResourceReservation*>* pending;
@property(nonatomic, strong) NSMutableDictionary<NSString*, MOSAICRunnerResourceSession*>* sessions;
/// ownerKey -> reservation token. A token may still be pending; ownership then
/// transfers naturally when that exact reservation becomes a live session.
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSString*>* focusedTokensByOwner;
@property(nonatomic, assign) MOSAICRunnerMemoryPressureState pressureState;
@end

@implementation MOSAICRunnerResourceManager

+ (instancetype)sharedManager {
    static MOSAICRunnerResourceManager* manager;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ manager = [[self alloc] initPrivate]; });
    return manager;
}

- (instancetype)initPrivate {
    self = [super init];
    if (!self) return nil;
    _queue = dispatch_queue_create("dev.mosaic.runner.resource-manager", DISPATCH_QUEUE_SERIAL);
    _pending = [NSMutableDictionary dictionary];
    _sessions = [NSMutableDictionary dictionary];
    _focusedTokensByOwner = [NSMutableDictionary dictionary];
    _pressureState = MOSAICRunnerMemoryPressureStateNormal;
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(applicationMemoryWarning:)
                                               name:UIApplicationDidReceiveMemoryWarningNotification
                                             object:nil];
    return self;
}

- (instancetype)init { return [MOSAICRunnerResourceManager sharedManager]; }

- (void)postStateChange {
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSNotificationCenter.defaultCenter
            postNotificationName:MOSAICRunnerResourceStateDidChangeNotification object:self];
    });
}

- (void)removeFocusOwnersForTokenLocked:(NSString*)token {
    if (token.length == 0) return;
    NSArray<NSString*>* owners = [self.focusedTokensByOwner allKeysForObject:token];
    [self.focusedTokensByOwner removeObjectsForKeys:owners];
}

- (NSUInteger)hardwareGuestLimit {
    const uint64_t physicalMB = NSProcessInfo.processInfo.physicalMemory / (1024ull * 1024ull);
    if (physicalMB < 4096ull) return 2;
    if (physicalMB < 6144ull) return 3;
    return 4;
}

- (NSUInteger)baseGuestLimitLocked {
    NSUInteger packagingLimit = MOSAICRunnerSlotCoordinator.sharedCoordinator.isStrictSlotPackagingAvailable
        ? MOSAICRunnerSlotCoordinator.sharedCoordinator.capacity : 1;
    NSUInteger limit = MIN(packagingLimit, [self hardwareGuestLimit]);
    NSInteger configured = [NSUserDefaults.standardUserDefaults integerForKey:@"MOSAICMaxActiveGuests"];
    if (configured >= 1 && configured <= 4) limit = MIN(limit, (NSUInteger)configured);
    return MAX((NSUInteger)1, limit);
}

- (NSUInteger)activeGuestLimitLocked {
    NSUInteger limit = [self baseGuestLimitLocked];
    if (self.pressureState == MOSAICRunnerMemoryPressureStateWarning && limit > 1) {
        limit -= 1;
    } else if (self.pressureState == MOSAICRunnerMemoryPressureStateCritical) {
        limit = 1;
    }
    return MAX((NSUInteger)1, limit);
}

- (NSUInteger)activeGuestCount {
    __block NSUInteger count = 0;
    dispatch_sync(self.queue, ^{ count = self.sessions.count; });
    return count;
}

- (NSUInteger)reservedGuestCount {
    __block NSUInteger count = 0;
    dispatch_sync(self.queue, ^{ count = self.pending.count; });
    return count;
}

- (NSUInteger)activeGuestLimit {
    __block NSUInteger limit = 1;
    dispatch_sync(self.queue, ^{ limit = [self activeGuestLimitLocked]; });
    return limit;
}

- (MOSAICRunnerMemoryPressureState)memoryPressureState {
    __block MOSAICRunnerMemoryPressureState state = MOSAICRunnerMemoryPressureStateNormal;
    dispatch_sync(self.queue, ^{ state = self.pressureState; });
    return state;
}

- (nullable MOSAICRunnerResourceReservation*)reserveGuestForAppKey:(NSString*)appKey
                                                             error:(NSError**)error {
    if (appKey.length == 0) {
        if (error != NULL) *error = MOSAICRunnerResourceError(1, @"Guest admission requires a stable app key.");
        return nil;
    }

    __block MOSAICRunnerResourceReservation* reservation = nil;
    __block NSError* failure = nil;
    dispatch_sync(self.queue, ^{
        const NSUInteger limit = [self activeGuestLimitLocked];
        const NSUInteger committed = self.sessions.count + self.pending.count;
        if (committed >= limit) {
            NSString* pressure = self.pressureState == MOSAICRunnerMemoryPressureStateCritical ? @"critica" :
                self.pressureState == MOSAICRunnerMemoryPressureStateWarning ? @"elevata" : @"normale";
            failure = MOSAICRunnerResourceError(2, [NSString stringWithFormat:
                @"Limite runner raggiunto (%lu/%lu, pressione memoria %@). Chiudi o termina un guest prima di avviarne un altro.",
                (unsigned long)committed, (unsigned long)limit, pressure]);
            return;
        }
        MOSAICRunnerResourceReservation* candidate = [[MOSAICRunnerResourceReservation alloc] init];
        candidate.token = NSUUID.UUID.UUIDString.lowercaseString;
        candidate.appKey = appKey;
        self.pending[candidate.token] = candidate;
        reservation = candidate;
    });
    if (reservation == nil && error != NULL) *error = failure;
    if (reservation != nil) [self postStateChange];
    return reservation;
}

- (void)cancelReservation:(MOSAICRunnerResourceReservation* _Nullable)reservation {
    if (reservation.token.length == 0) return;
    dispatch_async(self.queue, ^{
        if (self.pending[reservation.token] == nil) return;
        [self.pending removeObjectForKey:reservation.token];
        [self removeFocusOwnersForTokenLocked:reservation.token];
        [self postStateChange];
    });
}

- (void)attachReservation:(MOSAICRunnerResourceReservation*)reservation
              toController:(MosaicGuestConsoleController*)controller {
    if (reservation.token.length == 0 || controller == nil) return;
    dispatch_async(self.queue, ^{
        MOSAICRunnerResourceReservation* live = self.pending[reservation.token];
        if (live != nil) live.controller = controller;
    });
}

- (nullable MOSAICRunnerResourceReservation*)pendingReservationForControllerLocked:(MosaicGuestConsoleController*)controller {
    for (MOSAICRunnerResourceReservation* reservation in self.pending.allValues) {
        if (reservation.controller == controller) return reservation;
    }
    return nil;
}

- (nullable MOSAICRunnerResourceSession*)sessionForControllerLocked:(MosaicGuestConsoleController*)controller {
    for (MOSAICRunnerResourceSession* session in self.sessions.allValues) {
        if (session.controller == controller) return session;
    }
    return nil;
}

- (BOOL)sessionIsFocusedLocked:(MOSAICRunnerResourceSession*)session {
    if (session == nil || session.reservation.token.length == 0) return NO;
    return [self.focusedTokensByOwner.allValues containsObject:session.reservation.token];
}

- (NSUInteger)focusOwnerCountForSessionLocked:(MOSAICRunnerResourceSession*)session {
    if (session == nil || session.reservation.token.length == 0) return 0;
    NSUInteger count = 0;
    for (NSString* token in self.focusedTokensByOwner.allValues) {
        if ([token isEqualToString:session.reservation.token]) ++count;
    }
    return count;
}

- (void)guestController:(MosaicGuestConsoleController*)controller
   didStartWithInputKey:(NSString*)inputKey {
    if (controller == nil || inputKey.length == 0) return;
    dispatch_async(self.queue, ^{
        MOSAICRunnerResourceSession* existing = [self sessionForControllerLocked:controller];
        if (existing != nil) {
            existing.inputKey = inputKey;
            return;
        }
        MOSAICRunnerResourceReservation* reservation = [self pendingReservationForControllerLocked:controller];
        if (reservation == nil) return;
        [self.pending removeObjectForKey:reservation.token];
        MOSAICRunnerResourceSession* session = [[MOSAICRunnerResourceSession alloc] init];
        session.reservation = reservation;
        session.controller = controller;
        session.inputKey = inputKey;
        session.lastFocusDate = NSDate.date;
        self.sessions[reservation.token] = session;
        [self postStateChange];
    });
}

- (void)guestControllerDidTerminate:(MosaicGuestConsoleController*)controller {
    if (controller == nil) return;
    dispatch_async(self.queue, ^{
        MOSAICRunnerResourceReservation* pending = [self pendingReservationForControllerLocked:controller];
        if (pending != nil) {
            [self.pending removeObjectForKey:pending.token];
            [self removeFocusOwnersForTokenLocked:pending.token];
        }
        MOSAICRunnerResourceSession* session = [self sessionForControllerLocked:controller];
        if (session != nil) {
            NSString* token = session.reservation.token;
            [self removeFocusOwnersForTokenLocked:token];
            [self.sessions removeObjectForKey:token];
        }
        [self evaluatePressureEvictionLocked:@"Il limite dinamico è diminuito dopo la terminazione di un guest."];
        [self postStateChange];
    });
}

- (void)noteFocusForGuestController:(MosaicGuestConsoleController* _Nullable)controller
                            ownerKey:(NSString*)ownerKey {
    if (ownerKey.length == 0) return;
    NSString* stableOwner = [ownerKey copy];
    dispatch_async(self.queue, ^{
        if (controller == nil) {
            [self.focusedTokensByOwner removeObjectForKey:stableOwner];
            [self postStateChange];
            return;
        }

        MOSAICRunnerResourceSession* session = [self sessionForControllerLocked:controller];
        MOSAICRunnerResourceReservation* pending = session == nil
            ? [self pendingReservationForControllerLocked:controller] : nil;
        NSString* token = session != nil ? session.reservation.token : pending.token;
        if (token.length == 0) return;

        if (session != nil) session.lastFocusDate = NSDate.date;
        self.focusedTokensByOwner[stableOwner] = token;
        [self postStateChange];
    });
}

- (void)noteFocusForGuestController:(MosaicGuestConsoleController* _Nullable)controller {
    [self noteFocusForGuestController:controller ownerKey:kMosaicLegacyFocusOwner];
}

static NSUInteger MosaicMetricAfterToken(NSString* line, NSString* token) {
    NSRange range = [line rangeOfString:token];
    if (range.location == NSNotFound) return 0;
    NSUInteger cursor = NSMaxRange(range);
    NSUInteger value = 0;
    BOOL sawDigit = NO;
    while (cursor < line.length) {
        unichar c = [line characterAtIndex:cursor];
        if (c < '0' || c > '9') break;
        sawDigit = YES;
        if (value > (NSUIntegerMax - (NSUInteger)(c - '0')) / 10u) return NSUIntegerMax;
        value = value * 10u + (NSUInteger)(c - '0');
        ++cursor;
    }
    return sawDigit ? value : 0;
}

- (void)noteRunnerOutputLine:(NSString*)line
          fromGuestController:(MosaicGuestConsoleController*)controller {
    if (controller == nil || [line rangeOfString:@"[MosaicRunner] heartbeat"].location == NSNotFound) return;
    NSUInteger rss = MosaicMetricAfterToken(line, @"rss=");
    NSUInteger available = MosaicMetricAfterToken(line, @"avail=");
    dispatch_async(self.queue, ^{
        MOSAICRunnerResourceSession* session = [self sessionForControllerLocked:controller];
        if (session == nil) return;
        if (rss > 0) session.rssMB = rss;
        if (available > 0) session.availableMB = available;

        MOSAICRunnerMemoryPressureState next = self.pressureState;
        if (available > 0 && available <= 384) next = MOSAICRunnerMemoryPressureStateCritical;
        else if (available > 0 && available <= 768) next = MOSAICRunnerMemoryPressureStateWarning;
        else if (available >= 1280) next = MOSAICRunnerMemoryPressureStateNormal;
        BOOL changed = next != self.pressureState;
        self.pressureState = next;
        [self evaluatePressureEvictionLocked:next == MOSAICRunnerMemoryPressureStateCritical
            ? @"Memoria disponibile critica: Mosaic termina il guest LRU per proteggere le altre sessioni."
            : @"Pressione memoria elevata: Mosaic riduce la concorrenza dei runner."];
        if (changed || rss > 0 || available > 0) [self postStateChange];
    });
}

- (nullable MOSAICRunnerResourceSession*)leastRecentlyUsedSessionLocked {
    MOSAICRunnerResourceSession* selected = nil;
    for (MOSAICRunnerResourceSession* session in self.sessions.allValues) {
        if (session.evictionRequested) continue;
        if ([self sessionIsFocusedLocked:session] && self.sessions.count > 1) continue;
        if (selected == nil || [session.lastFocusDate compare:selected.lastFocusDate] == NSOrderedAscending) {
            selected = session;
        }
    }
    if (selected != nil || self.sessions.count <= 1) return selected;

    // If every live guest is focused by some independent scene, capacity must
    // still be enforceable under critical pressure. Fall back to the oldest
    // focused session rather than violating the dynamic limit indefinitely.
    for (MOSAICRunnerResourceSession* session in self.sessions.allValues) {
        if (session.evictionRequested) continue;
        if (selected == nil || [session.lastFocusDate compare:selected.lastFocusDate] == NSOrderedAscending)
            selected = session;
    }
    return selected;
}

- (void)evaluatePressureEvictionLocked:(NSString*)reason {
    const NSUInteger limit = [self activeGuestLimitLocked];
    if (self.sessions.count <= limit) return;
    MOSAICRunnerResourceSession* session = [self leastRecentlyUsedSessionLocked];
    if (session == nil || session.inputKey.length == 0) return;
    session.evictionRequested = YES;
    NSString* key = session.inputKey;
    NSString* token = session.reservation.token;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        BOOL accepted = MOSAICRequestGuestTermination(key, reason);
        if (!accepted) {
            dispatch_async(self.queue, ^{
                MOSAICRunnerResourceSession* live = self.sessions[token];
                if (live != nil) live.evictionRequested = NO;
                [self postStateChange];
            });
        }
    });
}

- (BOOL)requestEvictionOfLeastRecentlyUsedGuestWithReason:(NSString*)reason {
    __block MOSAICRunnerResourceSession* selected = nil;
    dispatch_sync(self.queue, ^{
        selected = [self leastRecentlyUsedSessionLocked];
        if (selected != nil) selected.evictionRequested = YES;
    });
    if (selected == nil || selected.inputKey.length == 0) return NO;
    BOOL accepted = MOSAICRequestGuestTermination(selected.inputKey,
        reason.length > 0 ? reason : @"Terminazione richiesta dal Resource Manager.");
    if (!accepted) {
        dispatch_async(self.queue, ^{
            MOSAICRunnerResourceSession* live = self.sessions[selected.reservation.token];
            if (live != nil) live.evictionRequested = NO;
            [self postStateChange];
        });
    } else {
        [self postStateChange];
    }
    return accepted;
}

- (void)applicationMemoryWarning:(NSNotification*)notification {
    (void)notification;
    dispatch_async(self.queue, ^{
        if (self.pressureState == MOSAICRunnerMemoryPressureStateNormal)
            self.pressureState = MOSAICRunnerMemoryPressureStateWarning;
        [self evaluatePressureEvictionLocked:
            @"iOS ha segnalato pressione memoria: Mosaic riduce le sessioni runner concorrenti."];
        [self postStateChange];
    });
}

- (NSArray<NSDictionary<NSString*, id>*>*)sessionSnapshots {
    __block NSArray<NSDictionary<NSString*, id>*>* result = nil;
    dispatch_sync(self.queue, ^{
        NSMutableArray* rows = [NSMutableArray arrayWithCapacity:self.sessions.count];
        for (MOSAICRunnerResourceSession* session in self.sessions.allValues) {
            NSUInteger slot = NSNotFound; uint64_t generation = 0;
            (void)MOSAICRunnerTransportKeyParse(session.inputKey, &slot, &generation);
            NSUInteger focusOwners = [self focusOwnerCountForSessionLocked:session];
            [rows addObject:@{
                @"appKey": session.reservation.appKey ?: @"",
                @"inputKey": session.inputKey ?: @"",
                @"slot": slot == NSNotFound ? @(-1) : @(slot),
                @"generation": @(generation),
                @"rssMB": @(session.rssMB),
                @"availableMB": @(session.availableMB),
                @"focused": @(focusOwners > 0),
                @"focusOwners": @(focusOwners),
                @"evictionRequested": @(session.evictionRequested),
                @"lastFocus": @([session.lastFocusDate timeIntervalSince1970]),
            }];
        }
        [rows sortUsingComparator:^NSComparisonResult(NSDictionary* left, NSDictionary* right) {
            NSNumber* l = left[@"lastFocus"]; NSNumber* r = right[@"lastFocus"];
            return [r compare:l];
        }];
        result = [rows copy];
    });
    return result ?: @[];
}

@end

NS_ASSUME_NONNULL_END
