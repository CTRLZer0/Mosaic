/*
 * Mosaic — application library.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: safe import, persistence and lifecycle metadata for guest bundles.
 * Changelog:
 * - 2026-08-27: accept DMG sources through the disk-image backend.
 */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// A single imported macOS application bundle.
@interface MOSAICLibraryEntry : NSObject

@property(nonatomic, copy) NSString* entryID;
@property(nonatomic, copy) NSString* name;
@property(nonatomic, copy, nullable) NSString* bundleIdentifier;
@property(nonatomic, copy, nullable) NSString* version;
@property(nonatomic, copy) NSString* executablePath;
@property(nonatomic, copy) NSString* relativePath;
@property(nonatomic, strong, nullable) NSURL* bundleURL;
@property(nonatomic, strong) NSDate* importedAt;
@property(nonatomic, strong, nullable) NSDate* lastLaunchAt;

/// Usage statistics, persisted alongside the entry.
@property(nonatomic, assign) NSInteger launchCount;
@property(nonatomic, assign) NSTimeInterval totalExecutionTime;

/// Custom grid order; lower values come first.
@property(nonatomic, assign) NSInteger orderIndex;

- (NSTimeInterval)averageExecutionTime;

@end

typedef NS_ENUM(NSInteger, MOSAICSortMode) {
    MOSAICSortModeCustom = 0,
    MOSAICSortModeName,
    MOSAICSortModeImportDate,
    MOSAICSortModeLastLaunch,
    MOSAICSortModeSize,
};

/// High-level compatibility state shown in the application library.  The
/// state is intentionally derived from the bundle on disk so it cannot become
/// stale when a preparation job replaces the AOT image.
typedef NS_ENUM(NSInteger, MOSAICCompatibilityState) {
    MOSAICCompatibilityStateReady = 0,
    MOSAICCompatibilityStatePreparationRequired,
    MOSAICCompatibilityStateExperimental,
    MOSAICCompatibilityStateUnsupported,
};

typedef void (^MOSAICLibraryImportProgressHandler)(NSUInteger completedItems,
                                                   NSUInteger totalItems,
                                                   double currentItemFraction);

/// Owns the library of imported apps: persistence, import, removal, icons,
/// sizes and usage statistics.
@interface MOSAICLibraryManager : NSObject

@property(nonatomic, readonly) NSArray<MOSAICLibraryEntry*>* apps;

+ (instancetype)sharedManager;

- (NSURL*)applicationsDirectory;
- (NSURL*)bundleURLForEntry:(MOSAICLibraryEntry*)entry;
- (nullable MOSAICLibraryEntry*)entryForBundlePath:(NSString*)bundlePath;
- (NSURL*)appDataDirectoryForEntry:(MOSAICLibraryEntry*)entry create:(BOOL)create;
- (BOOL)resetAppDataForEntry:(MOSAICLibraryEntry*)entry error:(NSError** _Nullable)error;
- (BOOL)isAOTReady:(MOSAICLibraryEntry*)entry;
- (MOSAICCompatibilityState)compatibilityStateForEntry:(MOSAICLibraryEntry*)entry;

/// Imports any mix of .app bundles, .zip archives and .dmg disk images. DMGs
/// are decoded through the platform disk-image backend before normal bundle
/// validation and persistence. Returns successful entries; `errors` collects
/// per-URL failure descriptions.
- (NSArray<MOSAICLibraryEntry*>*)importBundlesAtURLs:(NSArray<NSURL*>*)urls
                                              errors:(NSArray<NSError*>* _Nullable * _Nullable)errors;

- (NSArray<MOSAICLibraryEntry*>*)importBundlesAtURLs:(NSArray<NSURL*>*)urls
                                              errors:(NSArray<NSError*>* _Nullable * _Nullable)errors
                                            progress:(MOSAICLibraryImportProgressHandler _Nullable)progress;

- (void)removeEntry:(MOSAICLibraryEntry*)entry;
- (void)markLaunched:(MOSAICLibraryEntry*)entry duration:(NSTimeInterval)duration;
- (void)reorderApps:(NSArray<MOSAICLibraryEntry*>*)orderedApps;

/// Total on-disk size of the bundle, in bytes.
- (uint64_t)bundleSizeForEntry:(MOSAICLibraryEntry*)entry;
- (uint64_t)totalLibrarySize;

/// Icon extracted from the bundle (.icns), or a monogram fallback.
- (UIImage*)iconForEntry:(MOSAICLibraryEntry*)entry;

+ (NSString*)formattedSize:(uint64_t)bytes;
+ (NSString*)formattedDate:(NSDate*)date;

@end

NS_ASSUME_NONNULL_END
