/*
 * Mosaic — iPhone Home layout store.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: persistent phone Home membership independent from iPad desktop placement.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#import <Foundation/Foundation.h>

@class MOSAICLibraryEntry;

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MOSAICPhoneHomeDidChangeNotification;

@interface MosaicPhoneHomeStore : NSObject
+ (instancetype)sharedStore;
@property(nonatomic, readonly) NSArray<MOSAICLibraryEntry*>* homeEntries;
- (BOOL)isEntryOnHome:(MOSAICLibraryEntry*)entry;
- (void)setEntry:(MOSAICLibraryEntry*)entry onHome:(BOOL)enabled;
/// Prunes deleted entries and automatically adds library entries never seen by
/// this device before. Explicitly removed entries remain removed.
- (void)reconcileWithLibrary;
@end

NS_ASSUME_NONNULL_END
