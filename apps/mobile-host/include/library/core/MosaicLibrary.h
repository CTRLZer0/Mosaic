/*
 * Mosaic — application library.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: safe import, persistence and lifecycle metadata for Apple guest bundles.
 * Changelog:
 * - 2026-08-31: model native iOS/iPadOS guests in the shared application library.
 * - 2026-08-27: accept DMG sources through the disk-image backend.
 */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, MOSAICGuestKind) {
    MOSAICGuestKindMacOS = 0,
    MOSAICGuestKindUIKit = 1,
    MOSAICGuestKindAndroid = 2,
};

typedef NS_OPTIONS(NSUInteger, MOSAICMobileDeviceFamily) {
    MOSAICMobileDeviceFamilyNone = 0,
    MOSAICMobileDeviceFamilyIPhone = 1u << 0,
    MOSAICMobileDeviceFamilyIPad = 1u << 1,
};

/// A single imported application package, independent of guest operating system.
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
@property(nonatomic, assign) MOSAICGuestKind guestKind;
@property(nonatomic, assign) MOSAICMobileDeviceFamily mobileDeviceFamilies;

/// Usage statistics, persisted alongside the entry.
@property(nonatomic, assign) NSInteger launchCount;
@property(nonatomic, assign) NSTimeInterval totalExecutionTime;

/// Custom grid order; lower values come first.
@property(nonatomic, assign) NSInteger orderIndex;

@property(nonatomic, readonly, getter=isNativeMobileApplication) BOOL nativeMobileApplication;
@property(nonatomic, readonly, getter=isAndroidApplication) BOOL androidApplication;
@property(nonatomic, readonly) NSString* platformLabel;

- (NSTimeInterval)averageExecutionTime;

@end

typedef NS_ENUM(NSInteger, MOSAICSortMode) {
    MOSAICSortModeCustom = 0,
    MOSAICSortModeName,
    MOSAICSortModeImportDate,
    MOSAICSortModeLastLaunch,
    MOSAICSortModeSize,
};

/// High-level compatibility state shown in the application library. The state
/// is intentionally derived from the bundle on disk so it cannot become stale
/// when a preparation job replaces a cached execution image.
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

/// Imports any mix of Apple .app bundles, Android APKs, ZIP/IPA archives and macOS disk
/// images. Every imported application is normalized into the same library and
/// lifecycle model; platform-specific execution is selected later by launch.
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

/// Icon extracted from the bundle, or a monogram fallback.
- (UIImage*)iconForEntry:(MOSAICLibraryEntry*)entry;

+ (NSString*)formattedSize:(uint64_t)bytes;
+ (NSString*)formattedDate:(NSDate*)date;

@end

NS_ASSUME_NONNULL_END
