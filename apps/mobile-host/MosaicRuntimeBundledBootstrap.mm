/*
 * Mosaic — bundled runtime bootstrap installer.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Installs trusted baseline runtime archives shipped in the signed app
 *         through the normal verified RuntimePackageStore activation path.
 * Changelog:
 * - 2026-08-30: keep native runtime providers loadable by the host and repair
 *                older active packages that were patched as guest images.
 * - 2026-08-29: initial catalog-independent bootstrap installer.
 */
#import "MosaicRuntimeUpdateService.h"

#import <CommonCrypto/CommonDigest.h>
#import <mach-o/loader.h>

#import "MosaicCertificate.h"
#import "MosaicMachO.h"
#import "MosaicSigner.h"
#import "MosaicZip.h"

#include <mosaic/runtime/DynamicRuntimeAdapter.h>
#include <mosaic/runtime/RuntimePackage.h>
#include <mosaic/runtime/RuntimePackageStore.h>

NS_ASSUME_NONNULL_BEGIN

namespace {

NSError* BundledBootstrapError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.runtime-bootstrap" code:code userInfo:@{
        NSLocalizedDescriptionKey : message ?: @"Errore bootstrap runtime Mosaic."
    }];
}

NSString* SHA256Hex(NSData* data) {
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(data.bytes, (CC_LONG)data.length, digest);
    NSMutableString* result = [NSMutableString stringWithCapacity:CC_SHA256_DIGEST_LENGTH * 2];
    for (NSUInteger index = 0; index < CC_SHA256_DIGEST_LENGTH; ++index) {
        [result appendFormat:@"%02x", digest[index]];
    }
    return result;
}

BOOL SignRuntimeTree(NSURL* rootURL, NSString* packageID,
                     NSString* requiredEntry, NSError** error) {
    MOSAICSigningIdentity* identity = MOSAICLoadIdentityForGuests(error);
    if (identity == nil) return NO;

    NSString* canonicalRoot = rootURL.URLByStandardizingPath.path;
    if (![canonicalRoot hasSuffix:@"/"]) {
        canonicalRoot = [canonicalRoot stringByAppendingString:@"/"];
    }

    __block BOOL requiredEntrySigned = NO;
    NSDirectoryEnumerator<NSURL*>* enumerator = [NSFileManager.defaultManager
        enumeratorAtURL:rootURL
        includingPropertiesForKeys:@[ NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey ]
        options:NSDirectoryEnumerationSkipsHiddenFiles
        errorHandler:^BOOL(NSURL* url, NSError* enumerationError) {
            (void)url;
            if (error != nullptr && *error == nil) *error = enumerationError;
            return NO;
        }];

    NSUInteger signedCount = 0;
    for (NSURL* fileURL in enumerator) {
        @autoreleasepool {
            NSNumber* regular = nil;
            NSNumber* symbolic = nil;
            [fileURL getResourceValue:&regular forKey:NSURLIsRegularFileKey error:nil];
            [fileURL getResourceValue:&symbolic forKey:NSURLIsSymbolicLinkKey error:nil];
            if (!regular.boolValue || symbolic.boolValue) continue;

            NSString* standardized = fileURL.URLByStandardizingPath.path;
            if (![standardized hasPrefix:canonicalRoot]) {
                if (error != nullptr) *error = BundledBootstrapError(10,
                    @"Un file del bootstrap esce dalla directory di staging.");
                return NO;
            }
            NSString* relative = [standardized substringFromIndex:canonicalRoot.length];
            const BOOL isRequiredEntry = [relative isEqualToString:requiredEntry];

            NSData* image = [NSData dataWithContentsOfURL:fileURL
                                                  options:NSDataReadingMappedIfSafe
                                                    error:nil];
            if (image.length < sizeof(struct mach_header_64)) {
                if (isRequiredEntry && error != nullptr) {
                    *error = BundledBootstrapError(11,
                        @"L'entry provider bundled non è un Mach-O ARM64 valido.");
                }
                if (isRequiredEntry) return NO;
                continue;
            }

            NSError* imageError = nil;
            MOSAICMachOInfo* info = MOSAICParseMachO(image, &imageError);
            if (info == nil) {
                if (isRequiredEntry && error != nullptr) {
                    *error = imageError ?: BundledBootstrapError(12,
                        @"L'entry provider bundled non è un Mach-O supportato.");
                }
                if (isRequiredEntry) return NO;
                continue;
            }

            // Runtime providers are native Mosaic plug-ins loaded by the host,
            // not guest applications executed by an AOT runner. Patching the
            // provider rewrites Foundation/Security/libSystem to runner-only
            // compatibility frameworks that are not in the host app's rpath,
            // making dlopen fail and hiding the shell command behind exit 126.
            NSData* patched = nil;
            if (isRequiredEntry) {
                patched = image;
            } else if (info.filetype == MH_EXECUTE) {
                patched = MOSAICPatchGuestMachO(image, fileURL.lastPathComponent, &imageError);
            } else if (info.filetype == MH_DYLIB || info.filetype == MH_BUNDLE) {
                patched = MOSAICPatchGuestDylib(image, &imageError);
            } else {
                if (isRequiredEntry && error != nullptr) {
                    *error = BundledBootstrapError(13,
                        @"Tipo Mach-O dell'entry bootstrap non caricabile.");
                }
                if (isRequiredEntry) return NO;
                continue;
            }
            if (patched == nil) {
                if (error != nullptr) {
                    *error = imageError ?: BundledBootstrapError(14,
                        @"Patch Mach-O del bootstrap fallita.");
                }
                return NO;
            }

            NSString* signingIdentifier = [NSString stringWithFormat:@"%@.bootstrap.%lu",
                packageID, (unsigned long)signedCount];
            NSData* signedImage = MOSAICSignGuestMachO(
                patched, identity, signingIdentifier, &imageError);
            if (signedImage == nil ||
                ![signedImage writeToURL:fileURL options:NSDataWritingAtomic error:&imageError]) {
                if (error != nullptr) {
                    *error = imageError ?: BundledBootstrapError(15,
                        @"Firma Mach-O del bootstrap fallita.");
                }
                return NO;
            }
            if (isRequiredEntry) requiredEntrySigned = YES;
            ++signedCount;
        }
    }

    if (!requiredEntrySigned) {
        if (error != nullptr) {
            *error = BundledBootstrapError(16,
                @"L'entry provider bundled non è stata firmata durante lo staging.");
        }
        return NO;
    }
    return error == nullptr || *error == nil;
}

}  // namespace

@implementation MosaicRuntimeUpdateService (BundledBootstrap)

- (BOOL)installBundledBootstrapArchiveAtURL:(NSURL*)archiveURL
                                manifestURL:(NSURL*)manifestURL
                                      error:(NSError**)error {
    if (archiveURL == nil || manifestURL == nil ||
        !archiveURL.isFileURL || !manifestURL.isFileURL) {
        if (error != nullptr) *error = BundledBootstrapError(1,
            @"Archive o manifest bootstrap locali non validi.");
        return NO;
    }

    NSError* readError = nil;
    NSString* manifestText = [NSString stringWithContentsOfURL:manifestURL
                                                      encoding:NSUTF8StringEncoding
                                                         error:&readError];
    if (manifestText.length == 0) {
        if (error != nullptr) *error = readError ?: BundledBootstrapError(2,
            @"Manifest bootstrap bundled vuoto o non UTF-8.");
        return NO;
    }

    mosaic::runtime::RuntimePackageManifest manifest;
    const auto parseStatus = mosaic::runtime::parseRuntimePackageManifest(
        manifestText.UTF8String, manifest);
    const auto validationStatus = parseStatus
        ? mosaic::runtime::validateRuntimePackageManifest(manifest)
        : parseStatus;
    if (!parseStatus || !validationStatus || !manifest.bootstrapRequired) {
        if (error != nullptr) {
            const std::string message = !parseStatus ? parseStatus.message :
                (!validationStatus ? validationStatus.message :
                 "bundled package is not declared as bootstrap infrastructure");
            *error = BundledBootstrapError(3,
                [NSString stringWithUTF8String:message.c_str()] ?: @"Manifest bootstrap non valido.");
        }
        return NO;
    }

    const auto artifact = mosaic::runtime::selectRuntimeArtifact(manifest, "ios", "arm64");
    if (!artifact.has_value()) {
        if (error != nullptr) *error = BundledBootstrapError(4,
            @"Il bootstrap bundled non contiene un artefatto iOS arm64.");
        return NO;
    }

    mosaic::runtime::RuntimePackageStore store(
        std::filesystem::path(MOSAICRuntimePackageStoreRootURL().path.fileSystemRepresentation ?: ""));
    const auto prepareStatus = store.prepare();
    if (!prepareStatus) {
        if (error != nullptr) *error = BundledBootstrapError(5,
            [NSString stringWithUTF8String:prepareStatus.message.c_str()] ?:
            @"Impossibile preparare lo store runtime.");
        return NO;
    }

    // A signed application may contain an older baseline than a package that
    // was already updated from the catalog. Never downgrade it. If the
    // bundled version is already active, validate that its provider can be
    // loaded before treating it as complete. This repairs installations made
    // by builds that incorrectly patched the native provider as a guest image.
    const auto activeVersion = store.activeVersion(manifest.packageID);
    BOOL repairExisting = NO;
    if (activeVersion.has_value()) {
        const int versionComparison =
            mosaic::runtime::compareRuntimeVersions(*activeVersion, manifest.version);
        if (versionComparison > 0) return YES;
        if (versionComparison == 0) {
            mosaic::runtime::RuntimePackageManifest activeManifest;
            const auto activeManifestStatus = store.activeManifest(manifest.packageID, activeManifest);
            const auto activeArtifact = activeManifestStatus
                ? mosaic::runtime::selectRuntimeArtifact(activeManifest, "ios", "arm64")
                : std::nullopt;
            std::shared_ptr<mosaic::runtime::DynamicRuntimeAdapter> adapter;
            const auto loadStatus = activeArtifact.has_value()
                ? mosaic::runtime::DynamicRuntimeAdapter::load(
                    activeManifest, *activeArtifact,
                    store.packageVersionRoot(manifest.packageID, *activeVersion), adapter)
                : mosaic::core::Status::error(mosaic::core::StatusCode::NotFound,
                                               "active bootstrap artifact unavailable");
            if (loadStatus) return YES;
            repairExisting = YES;
            NSLog(@"[MosaicBootstrap] riparazione %@ %@: %s",
                  [NSString stringWithUTF8String:manifest.packageID.c_str()],
                  [NSString stringWithUTF8String:manifest.version.c_str()],
                  loadStatus.message.c_str());
        }
    }

    NSData* archiveData = [NSData dataWithContentsOfURL:archiveURL
                                                options:NSDataReadingMappedIfSafe
                                                  error:&readError];
    if (archiveData.length == 0) {
        if (error != nullptr) *error = readError ?: BundledBootstrapError(6,
            @"Archive bootstrap bundled vuoto.");
        return NO;
    }
    if (artifact->size > 0 && archiveData.length != artifact->size) {
        if (error != nullptr) *error = BundledBootstrapError(7,
            @"Dimensione dell'archive bootstrap bundled non valida.");
        return NO;
    }
    NSString* expectedSHA = [NSString stringWithUTF8String:artifact->sha256.c_str()];
    if ([SHA256Hex(archiveData) caseInsensitiveCompare:expectedSHA] != NSOrderedSame) {
        if (error != nullptr) *error = BundledBootstrapError(8,
            @"SHA-256 dell'archive bootstrap bundled non corrisponde al manifest.");
        return NO;
    }

    const auto stagingPath = store.createStagingPath(manifest.packageID, manifest.version);
    if (stagingPath.empty()) {
        if (error != nullptr) *error = BundledBootstrapError(9,
            @"Percorso staging del bootstrap non valido.");
        return NO;
    }
    NSURL* stagingURL = [NSURL fileURLWithFileSystemRepresentation:stagingPath.c_str()
                                                   isDirectory:YES
                                                 relativeToURL:nil];
    NSFileManager* fileManager = NSFileManager.defaultManager;
    [fileManager removeItemAtURL:stagingURL error:nil];

    NSError* extractionError = nil;
    if ([MosaicZip extractArchiveAtURL:archiveURL
                            toDirectory:stagingURL
                                 error:&extractionError] == nil) {
        [fileManager removeItemAtURL:stagingURL error:nil];
        if (error != nullptr) *error = extractionError ?: BundledBootstrapError(17,
            @"Estrazione del bootstrap bundled fallita.");
        return NO;
    }

    NSString* entryRelative = [NSString stringWithUTF8String:artifact->entryLibrary.c_str()];
    NSURL* entryURL = [stagingURL URLByAppendingPathComponent:entryRelative];
    BOOL entryIsDirectory = NO;
    if (![fileManager fileExistsAtPath:entryURL.path isDirectory:&entryIsDirectory] || entryIsDirectory) {
        [fileManager removeItemAtURL:stagingURL error:nil];
        if (error != nullptr) *error = BundledBootstrapError(18,
            @"Entry provider assente nel bootstrap bundled.");
        return NO;
    }

    NSError* signingError = nil;
    if (!SignRuntimeTree(stagingURL,
                         [NSString stringWithUTF8String:manifest.packageID.c_str()],
                         entryRelative,
                         &signingError)) {
        [fileManager removeItemAtURL:stagingURL error:nil];
        if (error != nullptr) *error = signingError ?: BundledBootstrapError(19,
            @"Preparazione/firma del bootstrap bundled fallita.");
        return NO;
    }

    const auto installStatus = store.installVerified(manifest, stagingPath, repairExisting);
    if (!installStatus) {
        [fileManager removeItemAtURL:stagingURL error:nil];
        if (error != nullptr) *error = BundledBootstrapError(20,
            [NSString stringWithUTF8String:installStatus.message.c_str()] ?:
            @"Installazione del bootstrap bundled fallita.");
        return NO;
    }
    const auto activationStatus = store.activate(manifest.packageID, manifest.version);
    if (!activationStatus) {
        if (error != nullptr) *error = BundledBootstrapError(21,
            [NSString stringWithUTF8String:activationStatus.message.c_str()] ?:
            @"Attivazione del bootstrap bundled fallita.");
        return NO;
    }
    return YES;
}

@end

NS_ASSUME_NONNULL_END
