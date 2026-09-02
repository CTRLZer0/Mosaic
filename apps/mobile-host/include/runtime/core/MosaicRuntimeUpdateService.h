/*
 * Mosaic — in-app runtime update service.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Multi-source runtime/toolchain/compatibility catalog discovery,
 *         install/update and rollback.
 * Changelog:
 * - 2026-08-29: install signed-app bootstrap archives without requiring the remote catalog.
 * - 2026-08-29: expose compatibility-pack payload identity and activation root.
 * - 2026-08-29: expose the canonical package-store root to runtime consumers.
 * - 2026-08-29: add persistent user sources, per-source schedules and provenance.
 * - 2026-08-29: expose product-facing package display metadata.
 * - 2026-08-29: support one catalog source containing multiple runtime manifests.
 * - 2026-08-29: initial service contract.
 */
#import <Foundation/Foundation.h>
#include <math.h>

NS_ASSUME_NONNULL_BEGIN

/// Canonical Application Support location used by both the updater and runtime
/// consumers. Keeping this path centralized prevents a terminal/runner from
/// accidentally bootstrapping a different package store than the updater.
NS_INLINE NSURL* MOSAICRuntimePackageStoreRootURL(void) {
    NSURL* applicationSupport = [NSFileManager.defaultManager
        URLForDirectory:NSApplicationSupportDirectory
               inDomain:NSUserDomainMask
      appropriateForURL:nil
                 create:YES
                  error:nil];
    return [applicationSupport URLByAppendingPathComponent:@"Mosaic/Runtimes" isDirectory:YES];
}

/// Flattened, immutable view of active compatibility packs. Runtime code only
/// needs this directory; versioned package storage and rollback remain owned by
/// RuntimePackageStore.
NS_INLINE NSURL* MOSAICCompatibilityPackActivationRootURL(void) {
    return [MOSAICRuntimePackageStoreRootURL()
        URLByAppendingPathComponent:@".compatibility-active" isDirectory:YES];
}

typedef NS_ENUM(NSUInteger, MOSAICRuntimePayloadKind) {
    MOSAICRuntimePayloadKindNativeProvider = 0,
    MOSAICRuntimePayloadKindCompatibilityPack = 1,
};

@interface MOSAICRuntimeSource : NSObject <NSCopying>
@property(nonatomic, copy) NSString* identifier;
@property(nonatomic, copy) NSString* displayName;
@property(nonatomic, strong) NSURL* catalogURL;
@property(nonatomic, assign, getter=isEnabled) BOOL enabled;
@property(nonatomic, assign, getter=isBuiltIn) BOOL builtIn;
/// Minimum interval between successful automatic checks. Manual checks ignore it.
@property(nonatomic, assign) NSTimeInterval checkInterval;
@property(nonatomic, strong, nullable) NSDate* lastCheckedAt;
@property(nonatomic, copy, nullable) NSString* lastError;
@end

@interface MOSAICRuntimeUpdateInfo : NSObject
@property(nonatomic, copy) NSString* packageID;
@property(nonatomic, copy) NSString* displayName;
@property(nonatomic, copy) NSString* summary;
@property(nonatomic, copy) NSString* availableVersion;
@property(nonatomic, copy, nullable) NSString* installedVersion;
@property(nonatomic, copy) NSString* manifestText;
@property(nonatomic, strong) NSURL* manifestURL;
@property(nonatomic, strong) NSURL* artifactURL;
@property(nonatomic, copy) NSString* artifactSHA256;
@property(nonatomic, copy) NSString* artifactEntry;
@property(nonatomic, assign) unsigned long long artifactSize;
@property(nonatomic, assign) MOSAICRuntimePayloadKind payloadKind;
@property(nonatomic, assign, getter=isUpdateAvailable) BOOL updateAvailable;
@property(nonatomic, copy) NSString* sourceIdentifier;
@property(nonatomic, copy) NSString* sourceName;
@property(nonatomic, assign) NSUInteger sourcePriority;
@end

@interface MosaicRuntimeUpdateService : NSObject
+ (instancetype)sharedService;

/// Backwards-compatible alias for the first source. New code should use `sources`.
@property(nonatomic, strong, nullable) NSURL* catalogSourceURL;
@property(nonatomic, readonly) NSArray<MOSAICRuntimeSource*>* sources;

/// Creates or repairs the non-removable official source without overwriting user sources.
- (void)ensureBuiltInSourceWithName:(NSString*)name catalogURL:(NSURL*)catalogURL;

/// User source mutation. Sources are HTTPS-only, capped, persisted locally and
/// retain insertion order as repository priority. Built-in sources cannot be removed.
- (nullable MOSAICRuntimeSource*)addSourceWithName:(NSString*)name
                                        catalogURL:(NSURL*)catalogURL
                                     checkInterval:(NSTimeInterval)checkInterval
                                             error:(NSError**)error;
- (BOOL)updateSource:(MOSAICRuntimeSource*)source error:(NSError**)error;
- (BOOL)removeSourceIdentifier:(NSString*)identifier error:(NSError**)error;

/// Manual discovery checks every enabled source regardless of its periodic interval.
- (void)checkForUpdatesWithCompletion:(void (^)(NSArray<MOSAICRuntimeUpdateInfo*>* updates,
                                                 NSError* _Nullable error))completion;
/// Automatic discovery checks only enabled sources whose interval has elapsed.
- (void)checkDueSourcesWithCompletion:(void (^)(NSArray<MOSAICRuntimeUpdateInfo*>* updates,
                                                 NSArray<NSError*>* errors))completion;
/// Earliest date at which one enabled source becomes due. Used for BGAppRefresh hints.
- (nullable NSDate*)nextPeriodicCheckDate;

- (void)checkManifestURL:(NSURL*)manifestURL
              completion:(void (^)(MOSAICRuntimeUpdateInfo* _Nullable info,
                                    NSError* _Nullable error))completion;
- (void)installUpdate:(MOSAICRuntimeUpdateInfo*)info
           completion:(void (^)(NSError* _Nullable error))completion;

/// Installs one bootstrap package shipped inside the signed Mosaic application.
/// The archive is still checked against the canonical manifest SHA-256/size and
/// follows the same Mach-O patch/sign, package-store install and atomic ACTIVE
/// transition used by network updates. Existing equal/newer ACTIVE versions are
/// left untouched. This API is synchronous and must be called off the main thread.
- (BOOL)installBundledBootstrapArchiveAtURL:(NSURL*)archiveURL
                                manifestURL:(NSURL*)manifestURL
                                      error:(NSError**)error;

- (BOOL)rollbackPackageID:(NSString*)packageID error:(NSError**)error;
- (nullable NSString*)activeVersionForPackageID:(NSString*)packageID;
@end

NS_ASSUME_NONNULL_END
