/*
 * Mosaic — in-app runtime update service implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Runtime catalog/manifest fetch, SHA-256 verification, ZIP staging,
 *         Mach-O patch/sign preparation, atomic activation and rollback.
 * Changelog:
 * - 2026-08-29: use manifest display name/summary for all package kinds.
 * - 2026-08-29: support multi-runtime catalogs and require signed provider entry.
 * - 2026-08-29: initial implementation.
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

static NSString* const kCatalogSourceDefaultsKey = @"MosaicRuntimeCatalogSourceURL";
static NSString* const kLegacyManifestSourceDefaultsKey = @"MosaicRuntimeManifestSourceURL";
static const NSUInteger kMaximumCatalogBytes = 256 * 1024;
static const NSUInteger kMaximumCatalogManifests = 32;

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
        configuration.HTTPMaximumConnectionsPerHost = 4;
        _session = [NSURLSession sessionWithConfiguration:configuration];
    }
    return self;
}

- (instancetype)init {
    return [MosaicRuntimeUpdateService sharedService];
}

- (NSURL*)catalogSourceURL {
    NSString* value = [NSUserDefaults.standardUserDefaults stringForKey:kCatalogSourceDefaultsKey];
    if (value.length == 0) {
        value = [NSUserDefaults.standardUserDefaults stringForKey:kLegacyManifestSourceDefaultsKey];
    }
    return value.length > 0 ? [NSURL URLWithString:value] : nil;
}

- (void)setCatalogSourceURL:(NSURL*)catalogSourceURL {
    [NSUserDefaults.standardUserDefaults removeObjectForKey:kLegacyManifestSourceDefaultsKey];
    if (catalogSourceURL == nil) {
        [NSUserDefaults.standardUserDefaults removeObjectForKey:kCatalogSourceDefaultsKey];
    } else {
        [NSUserDefaults.standardUserDefaults setObject:catalogSourceURL.absoluteString
                                                forKey:kCatalogSourceDefaultsKey];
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
    return std::filesystem::path(
        [applicationSupport.path stringByAppendingPathComponent:@"Mosaic/Runtimes"].fileSystemRepresentation);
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

static BOOL MosaicSignRuntimeTree(NSURL* rootURL,
                                  NSString* packageID,
                                  NSString* requiredEntry,
                                  NSError** error) {
    MOSAICSigningIdentity* identity = MOSAICLoadIdentityForGuests(error);
    if (identity == nil) return NO;

    NSString* canonicalRoot = rootURL.URLByStandardizingPath.path;
    if (![canonicalRoot hasSuffix:@"/"]) canonicalRoot = [canonicalRoot stringByAppendingString:@"/"];
    __block BOOL requiredEntrySigned = NO;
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

            NSString* standardized = fileURL.URLByStandardizingPath.path;
            NSString* relative = [standardized hasPrefix:canonicalRoot]
                ? [standardized substringFromIndex:canonicalRoot.length]
                : @"";
            const BOOL isRequiredEntry = [relative isEqualToString:requiredEntry];

            NSData* image = [NSData dataWithContentsOfURL:fileURL options:NSDataReadingMappedIfSafe error:nil];
            if (image.length < sizeof(struct mach_header_64)) {
                if (isRequiredEntry) {
                    if (error != nullptr) *error = MosaicRuntimeUpdateError(8, @"L'entry provider non è un Mach-O ARM64 valido.");
                    return NO;
                }
                continue;
            }
            NSError* parseError = nil;
            MOSAICMachOInfo* info = MOSAICParseMachO(image, &parseError);
            if (info == nil) {
                if (isRequiredEntry) {
                    if (error != nullptr) *error = parseError ?: MosaicRuntimeUpdateError(8, @"L'entry provider non è un Mach-O ARM64 supportato.");
                    return NO;
                }
                continue;
            }

            NSError* patchError = nil;
            NSData* patched = nil;
            if (info.filetype == MH_EXECUTE) {
                patched = MOSAICPatchGuestMachO(image, fileURL.lastPathComponent, &patchError);
            } else if (info.filetype == MH_DYLIB || info.filetype == MH_BUNDLE) {
                patched = MOSAICPatchGuestDylib(image, &patchError);
            } else {
                if (isRequiredEntry) {
                    if (error != nullptr) *error = MosaicRuntimeUpdateError(9, @"Tipo Mach-O dell'entry provider non caricabile.");
                    return NO;
                }
                continue;
            }
            if (patched == nil) {
                if (error != nullptr) *error = patchError ?: MosaicRuntimeUpdateError(10, @"Patch Mach-O runtime fallita.");
                return NO;
            }

            NSString* signingIdentifier = [NSString stringWithFormat:@"%@.%lu", packageID, (unsigned long)signedCount];
            NSData* signedImage = MOSAICSignGuestMachO(patched, identity, signingIdentifier, &patchError);
            if (signedImage == nil || ![signedImage writeToURL:fileURL options:NSDataWritingAtomic error:&patchError]) {
                if (error != nullptr) *error = patchError ?: MosaicRuntimeUpdateError(11, @"Firma Mach-O runtime fallita.");
                return NO;
            }
            if (isRequiredEntry) requiredEntrySigned = YES;
            ++signedCount;
        }
    }
    if (!requiredEntrySigned) {
        if (error != nullptr) *error = MosaicRuntimeUpdateError(12, @"L'entry provider non è stata firmata durante lo staging.");
        return NO;
    }
    return error == nullptr || *error == nil;
}

- (nullable NSString*)activeVersionForPackageID:(NSString*)packageID {
    mosaic::runtime::RuntimePackageStore store(MosaicRuntimeStoreRoot());
    const auto value = store.activeVersion(packageID.UTF8String ?: "");
    return value.has_value() ? [NSString stringWithUTF8String:value->c_str()] : nil;
}

- (MOSAICRuntimeUpdateInfo*)infoForManifestText:(NSString*)manifestText
                                      sourceURL:(NSURL*)sourceURL
                                          error:(NSError**)error {
    mosaic::runtime::RuntimePackageManifest manifest;
    const auto parseStatus = mosaic::runtime::parseRuntimePackageManifest(manifestText.UTF8String, manifest);
    if (!parseStatus) {
        if (error != nullptr) {
            *error = MosaicRuntimeUpdateError(20,
                [NSString stringWithUTF8String:parseStatus.message.c_str()] ?: @"Manifest runtime non valido.");
        }
        return nil;
    }
    const auto artifact = mosaic::runtime::selectRuntimeArtifact(manifest, "ios", "arm64");
    if (!artifact.has_value()) {
        if (error != nullptr) *error = MosaicRuntimeUpdateError(21, @"Nessun artefatto iOS arm64 nel manifest.");
        return nil;
    }
    NSURL* artifactURL = [NSURL URLWithString:[NSString stringWithUTF8String:artifact->url.c_str()]];
    if (![artifactURL.scheme.lowercaseString isEqualToString:@"https"]) {
        if (error != nullptr) *error = MosaicRuntimeUpdateError(22, @"L'artefatto runtime deve usare HTTPS.");
        return nil;
    }

    MOSAICRuntimeUpdateInfo* info = [[MOSAICRuntimeUpdateInfo alloc] init];
    info.packageID = [NSString stringWithUTF8String:manifest.packageID.c_str()];
    if (!manifest.displayName.empty()) {
        info.displayName = [NSString stringWithUTF8String:manifest.displayName.c_str()];
    } else {
        switch (manifest.kind) {
            case mosaic::runtime::RuntimePackageKind::NodeJS: info.displayName = @"Node.js"; break;
            case mosaic::runtime::RuntimePackageKind::Python: info.displayName = @"Python"; break;
            case mosaic::runtime::RuntimePackageKind::Bun: info.displayName = @"Bun"; break;
            case mosaic::runtime::RuntimePackageKind::Curl: info.displayName = @"curl"; break;
            case mosaic::runtime::RuntimePackageKind::Clang: info.displayName = @"LLVM / Clang"; break;
            case mosaic::runtime::RuntimePackageKind::Rustup: info.displayName = @"Rust"; break;
            case mosaic::runtime::RuntimePackageKind::GenericTool:
            case mosaic::runtime::RuntimePackageKind::Custom: info.displayName = info.packageID; break;
        }
    }
    info.summary = manifest.summary.empty()
        ? @""
        : [NSString stringWithUTF8String:manifest.summary.c_str()];
    info.availableVersion = [NSString stringWithUTF8String:manifest.version.c_str()];
    info.installedVersion = [self activeVersionForPackageID:info.packageID];
    info.manifestText = manifestText;
    info.manifestURL = sourceURL;
    info.artifactURL = artifactURL;
    info.artifactSHA256 = [NSString stringWithUTF8String:artifact->sha256.c_str()];
    info.artifactEntry = [NSString stringWithUTF8String:artifact->entryLibrary.c_str()];
    info.artifactSize = artifact->size;
    info.updateAvailable = info.installedVersion == nil ||
        mosaic::runtime::compareRuntimeVersions(info.availableVersion.UTF8String,
                                                info.installedVersion.UTF8String) > 0;
    return info;
}

- (void)checkManifestURL:(NSURL*)manifestURL
              completion:(void (^)(MOSAICRuntimeUpdateInfo* _Nullable, NSError* _Nullable))completion {
    if (manifestURL == nil || ![manifestURL.scheme.lowercaseString isEqualToString:@"https"]) {
        dispatch_async(dispatch_get_main_queue(), ^{
            completion(nil, MosaicRuntimeUpdateError(23, @"Il manifest runtime deve usare HTTPS."));
        });
        return;
    }
    [[self.session dataTaskWithURL:manifestURL completionHandler:^(NSData* data, NSURLResponse* response, NSError* networkError) {
        if (networkError != nil || data.length == 0) {
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(nil, networkError ?: MosaicRuntimeUpdateError(24, @"Manifest runtime vuoto."));
            });
            return;
        }
        NSHTTPURLResponse* http = (NSHTTPURLResponse*)response;
        if ([http isKindOfClass:NSHTTPURLResponse.class] && (http.statusCode < 200 || http.statusCode >= 300)) {
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(nil, MosaicRuntimeUpdateError(25, @"La sorgente runtime ha restituito un errore HTTP."));
            });
            return;
        }
        NSString* manifestText = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
        NSError* parseError = nil;
        MOSAICRuntimeUpdateInfo* info = manifestText.length > 0
            ? [self infoForManifestText:manifestText sourceURL:manifestURL error:&parseError] : nil;
        dispatch_async(dispatch_get_main_queue(), ^{
            completion(info, parseError ?: (info == nil ? MosaicRuntimeUpdateError(26, @"Manifest runtime non UTF-8.") : nil));
        });
    }] resume];
}

- (NSArray<NSURL*>*)manifestURLsFromCatalogText:(NSString*)text
                                      sourceURL:(NSURL*)sourceURL
                                          error:(NSError**)error {
    NSMutableArray<NSURL*>* urls = [NSMutableArray array];
    BOOL sawCatalogSchema = NO;
    for (NSString* rawLine in [text componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet]) {
        NSString* line = [rawLine stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        if (line.length == 0 || [line hasPrefix:@"#"]) continue;
        if ([line isEqualToString:@"catalog_schema=1"]) {
            sawCatalogSchema = YES;
            continue;
        }
        if (![line hasPrefix:@"manifest="]) continue;
        NSString* value = [line substringFromIndex:@"manifest=".length];
        NSURL* url = [NSURL URLWithString:value relativeToURL:sourceURL];
        url = url.absoluteURL;
        if (![url.scheme.lowercaseString isEqualToString:@"https"]) {
            if (error != nullptr) *error = MosaicRuntimeUpdateError(27, @"Il catalogo contiene un manifest non HTTPS.");
            return @[];
        }
        [urls addObject:url];
        if (urls.count > kMaximumCatalogManifests) {
            if (error != nullptr) *error = MosaicRuntimeUpdateError(28, @"Il catalogo runtime contiene troppi manifest.");
            return @[];
        }
    }
    if (!sawCatalogSchema || urls.count == 0) {
        if (error != nullptr) *error = MosaicRuntimeUpdateError(29, @"Catalogo runtime non valido o vuoto.");
        return @[];
    }
    return urls;
}

- (void)checkForUpdatesWithCompletion:(void (^)(NSArray<MOSAICRuntimeUpdateInfo*>*, NSError* _Nullable))completion {
    NSURL* sourceURL = self.catalogSourceURL;
    if (sourceURL == nil || ![sourceURL.scheme.lowercaseString isEqualToString:@"https"]) {
        dispatch_async(dispatch_get_main_queue(), ^{
            completion(@[], MosaicRuntimeUpdateError(30, @"Configura una sorgente catalogo HTTPS nelle impostazioni Runtime."));
        });
        return;
    }

    [[self.session dataTaskWithURL:sourceURL completionHandler:^(NSData* data, NSURLResponse* response, NSError* networkError) {
        if (networkError != nil || data.length == 0 || data.length > kMaximumCatalogBytes) {
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(@[], networkError ?: MosaicRuntimeUpdateError(31, @"Catalogo runtime vuoto o troppo grande."));
            });
            return;
        }
        NSString* text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
        if (text.length == 0) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(@[], MosaicRuntimeUpdateError(32, @"Catalogo runtime non UTF-8.")); });
            return;
        }

        if ([text rangeOfString:@"\nid="].location != NSNotFound || [text hasPrefix:@"id="]) {
            NSError* parseError = nil;
            MOSAICRuntimeUpdateInfo* info = [self infoForManifestText:text sourceURL:sourceURL error:&parseError];
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(info != nil ? @[ info ] : @[], parseError);
            });
            return;
        }

        NSError* catalogError = nil;
        NSArray<NSURL*>* manifestURLs = [self manifestURLsFromCatalogText:text sourceURL:sourceURL error:&catalogError];
        if (manifestURLs.count == 0) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(@[], catalogError); });
            return;
        }

        dispatch_group_t group = dispatch_group_create();
        NSMutableArray<MOSAICRuntimeUpdateInfo*>* results = [NSMutableArray array];
        __block NSError* firstError = nil;
        for (NSURL* manifestURL in manifestURLs) {
            dispatch_group_enter(group);
            [self checkManifestURL:manifestURL completion:^(MOSAICRuntimeUpdateInfo* info, NSError* error) {
                @synchronized(results) {
                    if (info != nil) [results addObject:info];
                    if (firstError == nil && error != nil) firstError = error;
                }
                dispatch_group_leave(group);
            }];
        }
        dispatch_group_notify(group, dispatch_get_main_queue(), ^{
            [results sortUsingComparator:^NSComparisonResult(MOSAICRuntimeUpdateInfo* left, MOSAICRuntimeUpdateInfo* right) {
                return [left.displayName localizedCaseInsensitiveCompare:right.displayName];
            }];
            completion([results copy], results.count == 0 ? firstError : nil);
        });
    }] resume];
}

- (void)installUpdate:(MOSAICRuntimeUpdateInfo*)info
           completion:(void (^)(NSError* _Nullable))completion {
    if (info == nil || ![info.artifactURL.scheme.lowercaseString isEqualToString:@"https"]) {
        completion(MosaicRuntimeUpdateError(40, @"Artefatto runtime non valido."));
        return;
    }

    [[self.session downloadTaskWithURL:info.artifactURL completionHandler:^(NSURL* temporaryURL, NSURLResponse* response, NSError* networkError) {
        if (networkError != nil || temporaryURL == nil) {
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(networkError ?: MosaicRuntimeUpdateError(41, @"Download runtime fallito."));
            });
            return;
        }
        NSHTTPURLResponse* http = (NSHTTPURLResponse*)response;
        if ([http isKindOfClass:NSHTTPURLResponse.class] && (http.statusCode < 200 || http.statusCode >= 300)) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(42, @"Download runtime: errore HTTP.")); });
            return;
        }
        NSData* archiveData = [NSData dataWithContentsOfURL:temporaryURL options:NSDataReadingMappedIfSafe error:nil];
        if (archiveData.length == 0 || (info.artifactSize > 0 && archiveData.length != info.artifactSize)) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(43, @"Dimensione package runtime non valida.")); });
            return;
        }
        if ([MosaicSHA256Hex(archiveData) caseInsensitiveCompare:info.artifactSHA256] != NSOrderedSame) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(44, @"SHA-256 del package runtime non corrisponde al manifest.")); });
            return;
        }

        mosaic::runtime::RuntimePackageManifest manifest;
        const auto parseStatus = mosaic::runtime::parseRuntimePackageManifest(info.manifestText.UTF8String, manifest);
        if (!parseStatus || manifest.packageID != (info.packageID.UTF8String ?: "") ||
            manifest.version != (info.availableVersion.UTF8String ?: "")) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(45, @"Manifest runtime cambiato o non coerente con l'update selezionato.")); });
            return;
        }
        const auto artifact = mosaic::runtime::selectRuntimeArtifact(manifest, "ios", "arm64");
        if (!artifact.has_value() || artifact->url != (info.artifactURL.absoluteString.UTF8String ?: "") ||
            artifact->sha256 != (info.artifactSHA256.UTF8String ?: "")) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(46, @"Artefatto runtime non coerente col manifest verificato.")); });
            return;
        }

        mosaic::runtime::RuntimePackageStore store(MosaicRuntimeStoreRoot());
        const auto prepareStatus = store.prepare();
        if (!prepareStatus) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(47, @"Impossibile preparare lo store runtime.")); });
            return;
        }
        const auto stagingPath = store.createStagingPath(manifest.packageID, manifest.version);
        if (stagingPath.empty()) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(48, @"Percorso staging runtime non valido.")); });
            return;
        }
        NSURL* stagingURL = [NSURL fileURLWithFileSystemRepresentation:stagingPath.c_str()
                                                     isDirectory:YES
                                                   relativeToURL:nil];
        NSError* extractionError = nil;
        if ([MosaicZip extractArchiveAtURL:temporaryURL toDirectory:stagingURL error:&extractionError] == nil) {
            [NSFileManager.defaultManager removeItemAtURL:stagingURL error:nil];
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(extractionError ?: MosaicRuntimeUpdateError(49, @"Estrazione runtime fallita."));
            });
            return;
        }
        NSString* entryRelative = [NSString stringWithUTF8String:artifact->entryLibrary.c_str()];
        NSURL* entryURL = [stagingURL URLByAppendingPathComponent:entryRelative];
        if (![NSFileManager.defaultManager fileExistsAtPath:entryURL.path]) {
            [NSFileManager.defaultManager removeItemAtURL:stagingURL error:nil];
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(50, @"Entry provider assente nel package runtime.")); });
            return;
        }

        NSError* signingError = nil;
        if (!MosaicSignRuntimeTree(stagingURL, info.packageID, entryRelative, &signingError)) {
            [NSFileManager.defaultManager removeItemAtURL:stagingURL error:nil];
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(signingError ?: MosaicRuntimeUpdateError(51, @"Firma runtime fallita."));
            });
            return;
        }
        const auto installStatus = store.installVerified(manifest, stagingPath);
        if (!installStatus) {
            [NSFileManager.defaultManager removeItemAtURL:stagingURL error:nil];
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(MosaicRuntimeUpdateError(52,
                    [NSString stringWithUTF8String:installStatus.message.c_str()] ?: @"Installazione runtime fallita."));
            });
            return;
        }
        const auto activationStatus = store.activate(manifest.packageID, manifest.version);
        if (!activationStatus) {
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(MosaicRuntimeUpdateError(53,
                    [NSString stringWithUTF8String:activationStatus.message.c_str()] ?: @"Attivazione runtime fallita."));
            });
            return;
        }
        dispatch_async(dispatch_get_main_queue(), ^{ completion(nil); });
    }] resume];
}

- (BOOL)rollbackPackageID:(NSString*)packageID error:(NSError**)error {
    mosaic::runtime::RuntimePackageStore store(MosaicRuntimeStoreRoot());
    const auto status = store.rollback(packageID.UTF8String ?: "");
    if (!status && error != nullptr) {
        *error = MosaicRuntimeUpdateError(60,
            [NSString stringWithUTF8String:status.message.c_str()] ?: @"Rollback runtime fallito.");
    }
    return static_cast<bool>(status);
}

@end

NS_ASSUME_NONNULL_END
