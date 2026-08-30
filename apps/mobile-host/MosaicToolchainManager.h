/*
 * Mosaic — runtime/toolchain package manager.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Bootstrap, dependency resolution and automatic package updates.
 * Changelog:
 * - 2026-08-29: expose catalog-independent signed-app bootstrap repair.
 * - 2026-08-29: define curl, POSIX tools and POSIX shell as bootstrap infrastructure.
 * - 2026-08-29: add one-pass batch installation for onboarding selections.
 * - 2026-08-29: initial manager.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSString* const MOSAICBootstrapCurlPackageID;
FOUNDATION_EXPORT NSString* const MOSAICBootstrapPOSIXToolsPackageID;
FOUNDATION_EXPORT NSString* const MOSAICBootstrapPOSIXShellPackageID;

@interface MosaicToolchainManager : NSObject
+ (instancetype)sharedManager;

/// YES only when the complete shell/network bootstrap set is ACTIVE. The app
/// never blocks presentation on this state; missing components trigger a full
/// official-source refresh in the background.
@property(nonatomic, readonly, getter=isBootstrapComplete) BOOL bootstrapComplete;

/// Repairs the minimum runtime baseline from archives embedded in Mosaic's
/// signed application bundle. Equal/newer ACTIVE versions are preserved. This
/// is synchronous because Terminal uses it as a first-command barrier; callers
/// must execute it away from the main thread. Missing resources are reported as
/// errors rather than weakening the package-store verification path.
- (NSArray<NSError*>*)ensureBundledBootstrapInstalled;

/// Legacy convenience for callers that explicitly want to ensure all bootstrap
/// packages exist. Normal app startup uses synchronizeAutomaticPackages... and
/// never blocks presentation on catalog/network state.
- (void)ensureBootstrapWithCompletion:(void (^)(NSError* _Nullable error))completion;

/// Applies updates for packages whose manifests opt into auto_update=true,
/// including the trusted bootstrap set. ACTIVE versions are left untouched
/// when the catalog does not advertise a newer release.
- (void)synchronizeAutomaticPackagesWithCompletion:
    (void (^)(NSArray<NSError*>* errors))completion;

/// Installs/updates a named package and all declared dependencies in
/// dependency order. Cycles and missing catalog dependencies fail closed.
- (void)installPackageID:(NSString*)packageID
              completion:(void (^)(NSError* _Nullable error))completion;

/// Resolves user-facing package names (for example `curl`, `node` or a
/// catalog display name) against the enabled catalogs and installs the
/// matching package plus its dependencies. Package IDs remain accepted too.
- (void)installPackageNames:(NSArray<NSString*>*)names
                  completion:(void (^)(NSError* _Nullable error))completion;

/// Resolves all selected packages against one catalog snapshot, de-duplicates
/// shared dependencies and installs the resulting graph exactly once. Used by
/// first-run onboarding and multi-select toolchain management.
- (void)installPackageIDs:(NSArray<NSString*>*)packageIDs
               completion:(void (^)(NSError* _Nullable error))completion;
@end

NS_ASSUME_NONNULL_END
