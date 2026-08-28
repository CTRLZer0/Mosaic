/*
 * Mosaic — desktop layout store.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: persistent user-selected desktop and dock application placement.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#import "MosaicDesktopLayoutStore.h"

#import "MosaicLibrary.h"

NS_ASSUME_NONNULL_BEGIN

NSNotificationName const MOSAICDesktopLayoutDidChangeNotification =
    @"MOSAICDesktopLayoutDidChangeNotification";

static NSString* const kDesktopEntriesKey = @"MOSAICDesktopEntryIDs";
static NSString* const kPinnedDockEntriesKey = @"MOSAICPinnedDockEntryIDs";

@implementation MOSAICDesktopLayoutStore

+ (instancetype)sharedStore {
    static MOSAICDesktopLayoutStore* store;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        store = [[MOSAICDesktopLayoutStore alloc] init];
    });
    return store;
}

- (NSArray<NSString*>*)identifiersForKey:(NSString*)key {
    NSArray* value = [NSUserDefaults.standardUserDefaults arrayForKey:key];
    if (![value isKindOfClass:NSArray.class]) return @[];
    NSMutableArray<NSString*>* identifiers = [NSMutableArray array];
    for (id object in value) {
        if ([object isKindOfClass:NSString.class] && [object length] > 0 &&
            ![identifiers containsObject:object]) {
            [identifiers addObject:object];
        }
    }
    return identifiers;
}

- (NSArray<MOSAICLibraryEntry*>*)entriesForKey:(NSString*)key {
    NSArray<NSString*>* identifiers = [self identifiersForKey:key];
    NSArray<MOSAICLibraryEntry*>* apps = MOSAICLibraryManager.sharedManager.apps;
    NSMutableDictionary<NSString*, MOSAICLibraryEntry*>* byIdentifier =
        [NSMutableDictionary dictionaryWithCapacity:apps.count];
    for (MOSAICLibraryEntry* entry in apps) {
        if (entry.entryID.length > 0) byIdentifier[entry.entryID] = entry;
    }
    NSMutableArray<MOSAICLibraryEntry*>* result = [NSMutableArray array];
    for (NSString* identifier in identifiers) {
        MOSAICLibraryEntry* entry = byIdentifier[identifier];
        if (entry != nil) [result addObject:entry];
    }
    return result;
}

- (NSArray<MOSAICLibraryEntry*>*)desktopEntries {
    return [self entriesForKey:kDesktopEntriesKey];
}

- (NSArray<MOSAICLibraryEntry*>*)pinnedDockEntries {
    return [self entriesForKey:kPinnedDockEntriesKey];
}

- (BOOL)isEntry:(MOSAICLibraryEntry*)entry inKey:(NSString*)key {
    if (entry.entryID.length == 0) return NO;
    return [[self identifiersForKey:key] containsObject:entry.entryID];
}

- (BOOL)isEntryOnDesktop:(MOSAICLibraryEntry*)entry {
    return [self isEntry:entry inKey:kDesktopEntriesKey];
}

- (BOOL)isEntryPinnedToDock:(MOSAICLibraryEntry*)entry {
    return [self isEntry:entry inKey:kPinnedDockEntriesKey];
}

- (void)setEntry:(MOSAICLibraryEntry*)entry enabled:(BOOL)enabled key:(NSString*)key {
    if (entry.entryID.length == 0) return;
    NSMutableArray<NSString*>* identifiers = [[self identifiersForKey:key] mutableCopy];
    BOOL contains = [identifiers containsObject:entry.entryID];
    if (enabled && !contains) {
        [identifiers addObject:entry.entryID];
    } else if (!enabled && contains) {
        [identifiers removeObject:entry.entryID];
    } else {
        return;
    }
    [NSUserDefaults.standardUserDefaults setObject:identifiers forKey:key];
    [NSNotificationCenter.defaultCenter
        postNotificationName:MOSAICDesktopLayoutDidChangeNotification object:self];
}

- (void)setEntry:(MOSAICLibraryEntry*)entry onDesktop:(BOOL)enabled {
    [self setEntry:entry enabled:enabled key:kDesktopEntriesKey];
}

- (void)setEntry:(MOSAICLibraryEntry*)entry pinnedToDock:(BOOL)enabled {
    [self setEntry:entry enabled:enabled key:kPinnedDockEntriesKey];
}

- (void)pruneMissingEntries {
    NSMutableSet<NSString*>* valid = [NSMutableSet set];
    for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
        if (entry.entryID.length > 0) [valid addObject:entry.entryID];
    }
    BOOL changed = NO;
    for (NSString* key in @[ kDesktopEntriesKey, kPinnedDockEntriesKey ]) {
        NSArray<NSString*>* current = [self identifiersForKey:key];
        NSPredicate* predicate = [NSPredicate predicateWithBlock:^BOOL(NSString* identifier,
                                                                        NSDictionary* bindings) {
            (void)bindings;
            return [valid containsObject:identifier];
        }];
        NSArray<NSString*>* filtered = [current filteredArrayUsingPredicate:predicate];
        if (![filtered isEqualToArray:current]) {
            [NSUserDefaults.standardUserDefaults setObject:filtered forKey:key];
            changed = YES;
        }
    }
    if (changed) {
        [NSNotificationCenter.defaultCenter
            postNotificationName:MOSAICDesktopLayoutDidChangeNotification object:self];
    }
}

@end

NS_ASSUME_NONNULL_END
