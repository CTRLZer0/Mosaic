/*
 * Mosaic — keyboard accessory preferences.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

static NSString* const MOSAICKeyboardAccessoryEnabledDefaultsKey = @"MOSAICKeyboardAccessoryEnabled";
static NSString* const MOSAICKeyboardGroupOrderDefaultsKey = @"MOSAICKeyboardGroupOrder";
static NSString* const MOSAICKeyboardActiveGroupDefaultsKey = @"MOSAICKeyboardActiveGroup";
static NSString* const MOSAICKeyboardPreferencesDidChangeNotification = @"MOSAICKeyboardPreferencesDidChange";

static NSString* const MOSAICKeyboardGroupModifiers = @"modifiers";
static NSString* const MOSAICKeyboardGroupNavigation = @"navigation";
static NSString* const MOSAICKeyboardGroupFunctions = @"functions";
static NSString* const MOSAICKeyboardGroupTerminal = @"terminal";

NS_INLINE NSArray<NSString*>* MOSAICKeyboardKnownGroups(void) {
    return @[ MOSAICKeyboardGroupModifiers, MOSAICKeyboardGroupNavigation,
              MOSAICKeyboardGroupFunctions, MOSAICKeyboardGroupTerminal ];
}
NS_INLINE BOOL MOSAICKeyboardAccessoryEnabled(void) {
    id stored = [NSUserDefaults.standardUserDefaults objectForKey:MOSAICKeyboardAccessoryEnabledDefaultsKey];
    return stored == nil ? YES : [stored boolValue];
}

NS_INLINE NSString* MOSAICKeyboardGroupEnabledDefaultsKey(NSString* group) {
    return [@"MOSAICKeyboardGroupEnabled." stringByAppendingString:group ?: @""];
}

NS_INLINE BOOL MOSAICKeyboardGroupEnabled(NSString* group) {
    NSString* key = MOSAICKeyboardGroupEnabledDefaultsKey(group);
    id stored = [NSUserDefaults.standardUserDefaults objectForKey:key];
    return stored == nil ? YES : [stored boolValue];
}

NS_INLINE NSArray<NSString*>* MOSAICKeyboardGroupOrder(void) {
    NSArray* stored = [NSUserDefaults.standardUserDefaults arrayForKey:MOSAICKeyboardGroupOrderDefaultsKey];
    NSMutableArray<NSString*>* result = [NSMutableArray array];
    for (id item in stored ?: @[]) {
        if ([item isKindOfClass:NSString.class] && [MOSAICKeyboardKnownGroups() containsObject:item] && ![result containsObject:item])
            [result addObject:item];
    }
    for (NSString* group in MOSAICKeyboardKnownGroups()) if (![result containsObject:group]) [result addObject:group];
    return result;
}
NS_INLINE NSString* _Nullable MOSAICKeyboardPreferredGroup(void) {
    NSString* group = [NSUserDefaults.standardUserDefaults stringForKey:MOSAICKeyboardActiveGroupDefaultsKey];
    if (![MOSAICKeyboardKnownGroups() containsObject:group] || [group isEqualToString:MOSAICKeyboardGroupModifiers]) return nil;
    return group;
}

NS_INLINE void MOSAICSetKeyboardPreferredGroup(NSString* group) {
    if (![MOSAICKeyboardKnownGroups() containsObject:group] || [group isEqualToString:MOSAICKeyboardGroupModifiers]) return;
    [NSUserDefaults.standardUserDefaults setObject:group forKey:MOSAICKeyboardActiveGroupDefaultsKey];
}

NS_INLINE void MOSAICPostKeyboardPreferencesChanged(void) {
    [NSNotificationCenter.defaultCenter postNotificationName:MOSAICKeyboardPreferencesDidChangeNotification object:nil];
}

NS_INLINE void MOSAICSetKeyboardAccessoryEnabled(BOOL enabled) {
    [NSUserDefaults.standardUserDefaults setBool:enabled forKey:MOSAICKeyboardAccessoryEnabledDefaultsKey];
    MOSAICPostKeyboardPreferencesChanged();
}

NS_INLINE void MOSAICSetKeyboardGroupEnabled(NSString* group, BOOL enabled) {
    if (![MOSAICKeyboardKnownGroups() containsObject:group]) return;
    [NSUserDefaults.standardUserDefaults setBool:enabled forKey:MOSAICKeyboardGroupEnabledDefaultsKey(group)];
    MOSAICPostKeyboardPreferencesChanged();
}

NS_INLINE void MOSAICSetKeyboardGroupOrder(NSArray<NSString*>* groups) {
    NSMutableArray<NSString*>* normalized = [NSMutableArray array];
    for (NSString* group in groups) {
        if ([MOSAICKeyboardKnownGroups() containsObject:group] && ![normalized containsObject:group]) [normalized addObject:group];
    }
    for (NSString* group in MOSAICKeyboardKnownGroups()) if (![normalized containsObject:group]) [normalized addObject:group];
    [NSUserDefaults.standardUserDefaults setObject:normalized forKey:MOSAICKeyboardGroupOrderDefaultsKey];
    MOSAICPostKeyboardPreferencesChanged();
}

NS_ASSUME_NONNULL_END
