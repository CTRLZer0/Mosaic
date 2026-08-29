/*
 * Mosaic — in-app runtime update service.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Downloads, verifies, signs, installs and rolls back runtime packages.
 * Changelog:
 * - 2026-08-29: expose product-facing package display metadata.
 * - 2026-08-29: support one catalog source containing multiple runtime manifests.
 * - 2026-08-29: initial service contract.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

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
@property(nonatomic, assign, getter=isUpdateAvailable) BOOL updateAvailable;
@end

@interface MosaicRuntimeUpdateService : NSObject
+ (instancetype)sharedService;

/// Catalog source configured by the user or deployment profile. The catalog is
/// a tiny UTF-8 document containing HTTPS `manifest=` lines. A direct runtime
/// manifest URL is accepted too for backwards compatibility.
@property(nonatomic, strong, nullable) NSURL* catalogSourceURL;

- (void)checkForUpdatesWithCompletion:(void (^)(NSArray<MOSAICRuntimeUpdateInfo*>* updates,
                                                 NSError* _Nullable error))completion;
- (void)checkManifestURL:(NSURL*)manifestURL
              completion:(void (^)(MOSAICRuntimeUpdateInfo* _Nullable info,
                                    NSError* _Nullable error))completion;
- (void)installUpdate:(MOSAICRuntimeUpdateInfo*)info
           completion:(void (^)(NSError* _Nullable error))completion;
- (BOOL)rollbackPackageID:(NSString*)packageID error:(NSError**)error;
- (nullable NSString*)activeVersionForPackageID:(NSString*)packageID;
@end

NS_ASSUME_NONNULL_END
