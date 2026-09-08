/*
 * Mosaic — terminal preferences.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: shared, sanitized preferences for the Mosaic guest user identity.
 * Changelog:
 * - 2026-09-07: make the terminal username the canonical guest/VFS username.
 * - 2026-08-29: add configurable terminal username with an "admin" default.
 */
#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

static NSString* const MOSAICTerminalUsernameDefaultsKey = @"MOSAICTerminalUsername";
static NSString* const MOSAICTerminalUsernameDidChangeNotification =
    @"MOSAICTerminalUsernameDidChangeNotification";

NS_INLINE NSString* MOSAICNormalizeTerminalUsername(NSString* _Nullable value) {
    NSString* trimmed = [value ?: @""
        stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (trimmed.length == 0) return @"admin";

    NSMutableCharacterSet* allowed = [NSCharacterSet.alphanumericCharacterSet mutableCopy];
    [allowed addCharactersInString:@"._-"];
    NSString* normalized = [[trimmed componentsSeparatedByCharactersInSet:allowed.invertedSet]
        componentsJoinedByString:@""];
    if (normalized.length == 0) return @"admin";
    if (normalized.length > 32) {
        normalized = [normalized substringToIndex:32];
    }
    return normalized;
}

NS_INLINE NSString* MOSAICTerminalUsername(void) {
    NSString* stored = [NSUserDefaults.standardUserDefaults
        stringForKey:MOSAICTerminalUsernameDefaultsKey];
    return MOSAICNormalizeTerminalUsername(stored);
}

NS_INLINE NSString* MOSAICGuestUsername(void) {
    return MOSAICTerminalUsername();
}

NS_INLINE NSString* MOSAICGuestHomePath(void) {
    return [@"/Users" stringByAppendingPathComponent:MOSAICGuestUsername()];
}

NS_INLINE void MOSAICSetTerminalUsername(NSString* _Nullable username) {
    NSString* previous = MOSAICTerminalUsername();
    NSString* normalized = MOSAICNormalizeTerminalUsername(username);
    [NSUserDefaults.standardUserDefaults setObject:normalized
                                            forKey:MOSAICTerminalUsernameDefaultsKey];
    if (![previous isEqualToString:normalized]) {
        [NSNotificationCenter.defaultCenter
            postNotificationName:MOSAICTerminalUsernameDidChangeNotification
                          object:nil
                        userInfo:@{ @"previous": previous, @"current": normalized }];
    }
}

NS_ASSUME_NONNULL_END
