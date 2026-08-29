/*
 * Mosaic — runtime/toolchain package manager.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Bootstrap, dependency resolution and automatic package updates.
 * Changelog: 2026-08-29 — initial manager.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSString* const MOSAICBootstrapCurlPackageID;

@interface MosaicToolchainManager : NSObject
+ (instancetype)sharedManager;

@property(nonatomic, readonly, getter=isBootstrapComplete) BOOL bootstrapComplete;

/// Ensures curl exists before the first normal Mosaic session. curl is always
/// checked for updates, independent of catalog auto-update policy.
- (void)ensureBootstrapWithCompletion:(void (^)(NSError* _Nullable error))completion;

/// Applies updates for packages whose manifests opt into auto_update=true,
/// plus curl. Failures are reported but never uninstall the active version.
- (void)synchronizeAutomaticPackagesWithCompletion:
    (void (^)(NSArray<NSError*>* errors))completion;

/// Installs/updates a named package and all declared dependencies in
/// dependency order. Cycles and missing catalog dependencies fail closed.
- (void)installPackageID:(NSString*)packageID
              completion:(void (^)(NSError* _Nullable error))completion;
@end

NS_ASSUME_NONNULL_END
