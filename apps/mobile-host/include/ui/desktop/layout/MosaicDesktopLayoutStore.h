/*
 * Mosaic — desktop layout store.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: persistent user-selected desktop and dock application placement.
 * Changelog:
 * - 2026-08-28: initial provider-independent desktop layout store.
 */
#import <Foundation/Foundation.h>

@class MOSAICLibraryEntry;

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MOSAICDesktopLayoutDidChangeNotification;

@interface MOSAICDesktopLayoutStore : NSObject

+ (instancetype)sharedStore;

@property(nonatomic, readonly) NSArray<MOSAICLibraryEntry*>* desktopEntries;
@property(nonatomic, readonly) NSArray<MOSAICLibraryEntry*>* pinnedDockEntries;

- (BOOL)isEntryOnDesktop:(MOSAICLibraryEntry*)entry;
- (BOOL)isEntryPinnedToDock:(MOSAICLibraryEntry*)entry;

- (void)setEntry:(MOSAICLibraryEntry*)entry onDesktop:(BOOL)enabled;
- (void)setEntry:(MOSAICLibraryEntry*)entry pinnedToDock:(BOOL)enabled;

/// Removes identifiers whose applications no longer exist while preserving the
/// relative order selected by the user.
- (void)pruneMissingEntries;

@end

NS_ASSUME_NONNULL_END
