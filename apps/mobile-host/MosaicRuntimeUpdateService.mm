/*
 * Mosaic — in-app runtime update service implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Runtime manifest fetch, SHA-256 verification, ZIP staging, Mach-O
 *         patch/sign preparation, atomic activation and rollback.
 * Changelog: 2026-08-29 — initial implementation.
 */
#import "MosaicRuntimeUpdateService.h"

#import <CommonCrypto/CommonDigest.h>
#import <mach-o/loader.h>

#import "MosaicCertificate.h"
#import "MosaicMachO.h"
#import "MosaicSigner.h"
#import "MosaicZip.h"

#include <mosaic/runtime/RuntimePackage.h>
#include <mosaic/runtime/RuntimePackageStore.h>

NS_ASSUME_NONNULL_BEGIN

static NSString* const kManifestSourceDefaultsKey = @"MosaicRuntimeManifestSourceURL";

@implementation MOSAICRuntimeUpdateInfo
@end

@interface MosaicRuntimeUpdateService ()
@property(nonatomic, strong) NSURLSession* session;
@end

@implementation MosaicRuntimeUpdateService

+ (instancetype)sharedService {
    static MosaicRuntimeUpdateService* service;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        service = [[MosaicRuntimeUpdateService alloc] initPrivate];
    });
    return service;
}

- (instancetype)initPrivate {
    self = [super init];
    if (self) {
        NSURLSessionConfiguration* configuration = NSURLSessionConfiguration.ephemeralSessionConfiguration;
        configuration.timeoutIntervalForRequest = 30.0;
        configuration.timeoutIntervalForResource = 300.0;
        configuration.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
        _session = [NSURLSession sessionWithConfiguration:configuration];
    }
    return self;
}

- (instancetype)init {
    return [MosaicRuntimeUpdateService sharedService];
}

- (NSURL*)manifestSourceURL {
    NSString* value = [NSUserDefaults.standardUserDefaults stringForKey:kManifestSourceDefaultsKey];
    return value.length > 0 ? [NSURL URLWithString:value] : nil;
}

- (void)setManifestSourceURL:(NSURL*)manifestSourceURL {
    if (manifestSourceURL == nil) {
        [NSUserDefaults.standardUserDefaults removeObjectForKey:kManifestSourceDefaultsKey];
    } else {
        [NSUserDefaults.standardUserDefaults setObject:manifestSourceURL.absoluteString
                                                forKey:kManifestSourceDefaultsKey];
    }
}

static NSError* MosaicRuntimeUpdateError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.runtime-update" code:code userInfo:@{
        NSLocalizedDescriptionKey : message ?: @"Errore aggiornamento runtime."
    }];
}

static std::filesystem::path MosaicRuntimeStoreRoot(void) {
    NSURL* applicationSupport = [NSFileManager.defaultManager
        URLForDirectory:NSApplicationSupportDirectory
               inDomain:NSUserDomainMask
      appropriateForURL:nil
                 create:YES
                  error:nil];
    return std::filesystem::path([applicationSupport.path stringByAppendingPathComponent:@"Mosaic/Runtimes"].fileSystemRepresentation);
}

static NSString* MosaicSHA256Hex(NSData* data) {
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(data.bytes, (CC_LONG)data.length, digest);
    NSMutableString* result = [NSMutableString stringWithCapacity:CC_SHA256_DIGEST_LENGTH * 2];
    for (NSUInteger index = 0; index < CC_SHA256_DIGEST_LENGTH; ++index) {
        [result appendFormat:@"%02x", digest[index]];
    }
    return result;
}

static BOOL MosaicSignRuntimeTree(NSURL* rootURL, NSString* packageID, NSError** error) {
    MOSAICSigningIdentity* identity = MOSAICLoadIdentityForGuests(error);
    if (identity == nil) return NO;

    NSDirectoryEnumerator<NSURL*>* enumerator = [NSFileManager.defaultManager
        enumeratorAtURL:rootURL
 includingPropertiesForKeys:@[ NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey ]
                    options:NSDirectoryEnumerationSkipsHiddenFiles
               errorHandler:^BOOL(NSURL* url, NSError* enumerationError) {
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

            NSData* image = [NSData dataWithContentsOfURL:fileURL options:NSDataReadingMappedIfSafe error:nil];
            if (image.length < sizeof(struct mach_header_64)) continue;
            NSError* parseError = nil;
            MOSAICMachOInfo* info = MOSAICParseMachO(image, &parseError);
            if (info == nil) continue;

            NSError* patchError = nil;
            NSData* patched = nil;
            if (info.filetype == MH_EXECUTE) {
                patched = MOSAICPatchGuestMachO(image, fileURL.lastPathComponent, &patchError);
            } else if (info.filetype == MH_DYLIB || info.filetype == MH_BUNDLE) {
                patched = MOSAICPatchGuestDylib(image, &patchError);
            } else {
                continue;
            }
            if (patched == nil) {
                if (error != nullptr) *error = patchError ?: MosaicRuntimeUpdateError(8, @"Patch Mach-O runtime fallita.");
                return NO;
            }

            NSString* signingIdentifier = [NSString stringWithFormat:@"%@.%lu", packageID, (unsigned long)signedCount];
            NSData* signedImage = MOSAICSignGuestMachO(patched, identity, signingIdentifier, &patchError);
            if (signedImage == nil || ![signedImage writeToURL:fileURL options:NSDataWritingAtomic error:&patchError]) {
                if (error != nullptr) *error = patchError ?: MosaicRuntimeUpdateError(9, @"Firma Mach-O runtime fallita.");
                return NO;
            }
            ++signedCount;
        }
    }
    return error == nullptr || *error == nil;
}

- (nullable NSString*)activeVersionForPackageID:(NSString*)packageID {
    mosaic::runtime::RuntimePackageStore store(MosaicRuntimeStoreRoot());
    const auto value = store.activeVersion(packageID.UTF8String ?: "");
    return value.has_value() ? [NSString stringWithUTF8String:value->c_str()] : nil;
}

- (void)checkForUpdateWithCompletion:(void (^)(MOSAICRuntimeUpdateInfo* _Nullable,
                                                NSError* _Nullable))completion {
    NSURL* sourceURL = self.manifestSourceURL;
    if (sourceURL == nil || ![sourceURL.scheme.lowercaseString isEqualToString:@"https"]) {
        dispatch_async(dispatch_get_main_queue(), ^{
            completion(nil, MosaicRuntimeUpdateError(1, @"Configura una sorgente manifest HTTPS nelle impostazioni Runtime."));
        });
        return;
    }

    [[self.session dataTaskWithURL:sourceURL completionHandler:^(NSData* data, NSURLResponse* response, NSError* networkError) {
        if (networkError != nil || data.length == 0) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(nil, networkError ?: MosaicRuntimeUpdateError(2, @"Manifest runtime vuoto.")); });
            return;
        }
        NSHTTPURLResponse* http = (NSHTTPURLResponse*)response;
        if ([http isKindOfClass:NSHTTPURLResponse.class] && (http.statusCode < 200 || http.statusCode >= 300)) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(nil, MosaicRuntimeUpdateError(3, @"La sorgente runtime ha restituito un errore HTTP.")); });
            return;
        }
        NSString* manifestText = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
        if (manifestText.length == 0) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(nil, MosaicRuntimeUpdateError(4, @"Manifest runtime non UTF-8.")); });
            return;
        }

        mosaic::runtime::RuntimePackageManifest manifest;
        const auto parseStatus = mosaic::runtime::parseRuntimePackageManifest(manifestText.UTF8String, manifest);
        if (!parseStatus) {
            NSString* message = [NSString stringWithUTF8String:parseStatus.message.c_str()] ?: @"Manifest runtime non valido.";
            dispatch_async(dispatch_get_main_queue(), ^{ completion(nil, MosaicRuntimeUpdateError(5, message)); });
            return;
        }
        const auto artifact = mosaic::runtime::selectRuntimeArtifact(manifest, "ios", "arm64");
        if (!artifact.has_value()) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(nil, MosaicRuntimeUpdateError(6, @"Nessun artefatto iOS arm64 nel manifest.")); });
            return;
        }

        MOSAICRuntimeUpdateInfo* info = [[MOSAICRuntimeUpdateInfo alloc] init];
        info.packageID = [NSString stringWithUTF8String:manifest.packageID.c_str()];
        info.displayName = info.packageID;
        info.availableVersion = [NSString stringWithUTF8String:manifest.version.c_str()];
        info.installedVersion = [self activeVersionForPackageID:info.packageID];
        info.manifestText = manifestText;
        info.manifestURL = sourceURL;
        info.artifactURL = [NSURL URLWithString:[NSString stringWithUTF8String:artifact->url.c_str()]];
        info.artifactSHA256 = [NSString stringWithUTF8String:artifact->sha256.c_str()];
        info.artifactEntry = [NSString stringWithUTF8String:artifact->entryLibrary.c_str()];
        info.artifactSize = artifact->size;
        info.updateAvailable = info.installedVersion == nil ||
            mosaic::runtime::compareRuntimeVersions(info.availableVersion.UTF8String,
                                                    info.installedVersion.UTF8String) > 0;
        dispatch_async(dispatch_get_main_queue(), ^{ completion(info, nil); });
    }] resume];
}

- (void)installUpdate:(MOSAICRuntimeUpdateInfo*)info
           completion:(void (^)(NSError* _Nullable))completion {
    if (info == nil || ![info.artifactURL.scheme.lowercaseString isEqualToString:@"https"]) {
        completion(MosaicRuntimeUpdateError(10, @"Artefatto runtime non valido."));
        return;
    }

    [[self.session downloadTaskWithURL:info.artifactURL completionHandler:^(NSURL* temporaryURL, NSURLResponse* response, NSError* networkError) {
        if (networkError != nil || temporaryURL == nil) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(networkError ?: MosaicRuntimeUpdateError(11, @"Download runtime fallito.")); });
            return;
        }
        NSData* archiveData = [NSData dataWithContentsOfURL:temporaryURL options:NSDataReadingMappedIfSafe error:nil];
        if (archiveData.length == 0 || (info.artifactSize > 0 && archiveData.length != info.artifactSize)) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(12, @"Dimensione package runtime non valida.")); });
            return;
        }
        if (![MosaicSHA256Hex(archiveData) caseInsensitiveCompare:info.artifactSHA256] == NSOrderedSame) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(13, @"SHA-256 del package runtime non corrisponde al manifest.")); });
            return;
        }

        mosaic::runtime::RuntimePackageManifest manifest;
        const auto parseStatus = mosaic::runtime::parseRuntimePackageManifest(info.manifestText.UTF8String, manifest);
        if (!parseStatus) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(14, @"Manifest runtime cambiato o non valido.")); });
            return;
        }

        mosaic::runtime::RuntimePackageStore store(MosaicRuntimeStoreRoot());
        const auto prepareStatus = store.prepare();
        if (!prepareStatus) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(15, @"Impossibile preparare lo store runtime.")); });
            return;
        }
        const auto stagingPath = store.createStagingPath(manifest.packageID, manifest.version);
        NSURL* stagingURL = [NSURL fileURLWithFileSystemRepresentation:stagingPath.c_str() isDirectory:YES relativeToURL:nil];
        NSError* extractionError = nil;
        if ([MosaicZip extractArchiveAtURL:temporaryURL toDirectory:stagingURL error:&extractionError] == nil) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(extractionError ?: MosaicRuntimeUpdateError(16, @"Estrazione runtime fallita.")); });
            return;
        }
        const auto artifact = mosaic::runtime::selectRuntimeArtifact(manifest, "ios", "arm64");
        if (!artifact.has_value()) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(17, @"Artefatto runtime incompatibile.")); });
            return;
        }
        NSURL* entryURL = [stagingURL URLByAppendingPathComponent:[NSString stringWithUTF8String:artifact->entryLibrary.c_str()]];
        if (![NSFileManager.defaultManager fileExistsAtPath:entryURL.path]) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(18, @"Entry provider assente nel package runtime.")); });
            return;
        }

        NSError* signingError = nil;
        if (!MosaicSignRuntimeTree(stagingURL, info.packageID, &signingError)) {
            [NSFileManager.defaultManager removeItemAtURL:stagingURL error:nil];
            dispatch_async(dispatch_get_main_queue(), ^{ completion(signingError ?: MosaicRuntimeUpdateError(19, @"Firma runtime fallita.")); });
            return;
        }
        const auto installStatus = store.installVerified(manifest, stagingPath);
        if (!installStatus) {
            [NSFileManager.defaultManager removeItemAtURL:stagingURL error:nil];
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(20, [NSString stringWithUTF8String:installStatus.message.c_str()])); });
            return;
        }
        const auto activationStatus = store.activate(manifest.packageID, manifest.version);
        if (!activationStatus) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(21, [NSString stringWithUTF8String:activationStatus.message.c_str()])); });
            return;
        }
        dispatch_async(dispatch_get_main_queue(), ^{ completion(nil); });
    }] resume];
}

- (BOOL)rollbackPackageID:(NSString*)packageID error:(NSError**)error {
    mosaic::runtime::RuntimePackageStore store(MosaicRuntimeStoreRoot());
    const auto status = store.rollback(packageID.UTF8String ?: "");
    if (!status && error != nullptr) {
        *error = MosaicRuntimeUpdateError(22, [NSString stringWithUTF8String:status.message.c_str()]);
    }
    return static_cast<bool>(status);
}

@end

NS_ASSUME_NONNULL_END
