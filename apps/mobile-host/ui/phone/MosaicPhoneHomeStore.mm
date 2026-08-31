/*
 * Mosaic — iPhone Home layout store.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: persistent phone Home membership independent from iPad desktop placement.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#import "MosaicPhoneHomeStore.h"

#import "MosaicLibrary.h"

NS_ASSUME_NONNULL_BEGIN

NSNotificationName const MOSAICPhoneHomeDidChangeNotification = @"MOSAICPhoneHomeDidChangeNotification";

static NSString* const kPhoneHomeIDsKey = @"MOSAICPhoneHomeEntryIDs";
static NSString* const kPhoneKnownIDsKey = @"MOSAICPhoneKnownEntryIDs";

@implementation MosaicPhoneHomeStore

+ (instancetype)sharedStore {
    static MosaicPhoneHomeStore* store;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ store = [[self alloc] init]; });
    return store;
}

- (NSArray<NSString*>*)storedIDsForKey:(NSString*)key {
    NSArray* value = [NSUserDefaults.standardUserDefaults arrayForKey:key];
    if (![value isKindOfClass:NSArray.class]) return @[];
    NSMutableArray<NSString*>* strings = [NSMutableArray array];
    for (id candidate in value) {
        if ([candidate isKindOfClass:NSString.class] && [candidate length] > 0) [strings addObject:candidate];
    }
    return strings;
}

- (void)reconcileWithLibrary {
    NSArray<MOSAICLibraryEntry*>* library = MOSAICLibraryManager.sharedManager.apps;
    NSMutableDictionary<NSString*, MOSAICLibraryEntry*>* byID = [NSMutableDictionary dictionaryWithCapacity:library.count];
    for (MOSAICLibraryEntry* entry in library) {
        if (entry.entryID.length > 0) byID[entry.entryID] = entry;
    }

    NSMutableArray<NSString*>* home = [[self storedIDsForKey:kPhoneHomeIDsKey] mutableCopy];
    NSMutableArray<NSString*>* known = [[self storedIDsForKey:kPhoneKnownIDsKey] mutableCopy];
    NSSet<NSString*>* valid = [NSSet setWithArray:byID.allKeys];

    [home filterUsingPredicate:[NSPredicate predicateWithBlock:^BOOL(NSString* entryID, NSDictionary* bindings) {
        (void)bindings; return [valid containsObject:entryID];
    }]];
    [known filterUsingPredicate:[NSPredicate predicateWithBlock:^BOOL(NSString* entryID, NSDictionary* bindings) {
        (void)bindings; return [valid containsObject:entryID];
    }]];

    NSMutableSet<NSString*>* knownSet = [NSMutableSet setWithArray:known];
    for (MOSAICLibraryEntry* entry in library) {
        if (entry.entryID.length == 0 || [knownSet containsObject:entry.entryID]) continue;
        [known addObject:entry.entryID];
        [knownSet addObject:entry.entryID];
        [home addObject:entry.entryID];
    }

    [NSUserDefaults.standardUserDefaults setObject:home forKey:kPhoneHomeIDsKey];
    [NSUserDefaults.standardUserDefaults setObject:known forKey:kPhoneKnownIDsKey];
}

- (NSArray<MOSAICLibraryEntry*>*)homeEntries {
    [self reconcileWithLibrary];
    NSArray<NSString*>* ids = [self storedIDsForKey:kPhoneHomeIDsKey];
    NSMutableDictionary<NSString*, MOSAICLibraryEntry*>* byID = [NSMutableDictionary dictionary];
    for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
        if (entry.entryID.length > 0) byID[entry.entryID] = entry;
    }
    NSMutableArray<MOSAICLibraryEntry*>* result = [NSMutableArray arrayWithCapacity:ids.count];
    for (NSString* entryID in ids) {
        MOSAICLibraryEntry* entry = byID[entryID];
        if (entry != nil) [result addObject:entry];
    }
    return result;
}

- (BOOL)isEntryOnHome:(MOSAICLibraryEntry*)entry {
    if (entry.entryID.length == 0) return NO;
    return [[self storedIDsForKey:kPhoneHomeIDsKey] containsObject:entry.entryID];
}

- (void)setEntry:(MOSAICLibraryEntry*)entry onHome:(BOOL)enabled {
    if (entry.entryID.length == 0) return;
    [self reconcileWithLibrary];
    NSMutableArray<NSString*>* home = [[self storedIDsForKey:kPhoneHomeIDsKey] mutableCopy];
    BOOL contains = [home containsObject:entry.entryID];
    if (enabled && !contains) [home addObject:entry.entryID];
    if (!enabled && contains) [home removeObject:entry.entryID];
    [NSUserDefaults.standardUserDefaults setObject:home forKey:kPhoneHomeIDsKey];
    [NSNotificationCenter.defaultCenter postNotificationName:MOSAICPhoneHomeDidChangeNotification object:self];
}

@end

NS_ASSUME_NONNULL_END
