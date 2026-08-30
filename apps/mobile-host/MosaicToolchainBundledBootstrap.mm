/*
 * Mosaic — catalog-independent toolchain bootstrap.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Repairs mandatory curl/POSIX infrastructure from signed application
 *         resources before consulting any network catalog.
 * Changelog:
 * - 2026-08-29: initial bundled bootstrap baseline.
 */
#import "MosaicToolchainManager.h"
#import "MosaicRuntimeUpdateService.h"

NS_ASSUME_NONNULL_BEGIN

namespace {

NSError* BundledToolchainError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.toolchains.bootstrap" code:code userInfo:@{
        NSLocalizedDescriptionKey : message ?: @"Bootstrap locale Mosaic non disponibile."
    }];
}

NSURL* BootstrapResourceRoot(void) {
    return [NSBundle.mainBundle.bundleURL URLByAppendingPathComponent:
        @"Mosaic/BootstrapRuntimes" isDirectory:YES];
}

}  // namespace

@implementation MosaicToolchainManager (BundledBootstrap)

- (NSArray<NSError*>*)ensureBundledBootstrapInstalled {
    @synchronized(self) {
        MosaicRuntimeUpdateService* service = MosaicRuntimeUpdateService.sharedService;
        NSArray<NSDictionary<NSString*, NSString*>*>* packages = @[
            @{ @"id": MOSAICBootstrapCurlPackageID, @"resource": @"curl" },
            @{ @"id": MOSAICBootstrapPOSIXToolsPackageID, @"resource": @"posix-tools" },
            @{ @"id": MOSAICBootstrapPOSIXShellPackageID, @"resource": @"posix-shell" },
        ];
        NSMutableArray<NSError*>* errors = [NSMutableArray array];
        NSURL* root = BootstrapResourceRoot();
        NSFileManager* fileManager = NSFileManager.defaultManager;

        for (NSDictionary<NSString*, NSString*>* package in packages) {
            NSString* packageID = package[@"id"];
            NSString* resource = package[@"resource"];
            NSURL* archiveURL = [root URLByAppendingPathComponent:
                [resource stringByAppendingPathExtension:@"zip"]];
            NSURL* manifestURL = [root URLByAppendingPathComponent:
                [resource stringByAppendingPathExtension:@"manifest"]];

            // Development builds may intentionally skip packaging the baseline.
            // If a valid ACTIVE package is already present, it is sufficient and
            // the absence of the embedded floor is not an operational failure.
            const BOOL archiveExists = [fileManager fileExistsAtPath:archiveURL.path];
            const BOOL manifestExists = [fileManager fileExistsAtPath:manifestURL.path];
            if (!archiveExists || !manifestExists) {
                if ([service activeVersionForPackageID:packageID].length > 0) continue;
                [errors addObject:BundledToolchainError(1,
                    [NSString stringWithFormat:
                        @"Risorsa bootstrap %@ assente dal bundle Mosaic.", resource])];
                continue;
            }

            NSError* installError = nil;
            if (![service installBundledBootstrapArchiveAtURL:archiveURL
                                                  manifestURL:manifestURL
                                                        error:&installError]) {
                [errors addObject:installError ?: BundledToolchainError(2,
                    [NSString stringWithFormat:@"Installazione bootstrap %@ fallita.",
                                               packageID])];
            }
        }
        return [errors copy];
    }
}

@end

NS_ASSUME_NONNULL_END
