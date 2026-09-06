/*
 * Mosaic — in-app runtime update service implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Multi-source catalog fetch, SHA-256 verification, ZIP staging,
 *         payload validation, atomic activation and rollback.
 * Changelog:
 * - 2026-08-29: install validated .mosaicpack payloads through the shared package store.
 * - 2026-08-29: add persisted multi-source catalogs with per-source periodic checks.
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
#import "MosaicLocalization.h"

#include <mosaic/compatibility/SupportPack.h>
#include <mosaic/runtime/RuntimePackage.h>
#include <mosaic/runtime/RuntimePackageStore.h>

NS_ASSUME_NONNULL_BEGIN

static NSString* const kSourcesDefaultsKey = @"MosaicRuntimeCatalogSourcesV1";
static NSString* const kCatalogSourceDefaultsKey = @"MosaicRuntimeCatalogSourceURL";
static NSString* const kLegacyManifestSourceDefaultsKey = @"MosaicRuntimeManifestSourceURL";
static const NSUInteger kMaximumSources = 16;
static const NSUInteger kMaximumCatalogBytes = 256 * 1024;
static const NSUInteger kMaximumCatalogManifests = 64;
static const NSTimeInterval kMinimumCheckInterval = 60.0 * 60.0;
static const NSTimeInterval kMaximumCheckInterval = 7.0 * 24.0 * 60.0 * 60.0;
static const NSTimeInterval kDefaultCheckInterval = 6.0 * 60.0 * 60.0;

@implementation MOSAICRuntimeSource
- (id)copyWithZone:(NSZone* _Nullable)zone {
    MOSAICRuntimeSource* copy = [[[self class] allocWithZone:zone] init];
    copy.identifier = self.identifier;
    copy.displayName = self.displayName;
    copy.catalogURL = self.catalogURL;
    copy.enabled = self.enabled;
    copy.builtIn = self.builtIn;
    copy.checkInterval = self.checkInterval;
    copy.lastCheckedAt = self.lastCheckedAt;
    copy.lastError = self.lastError;
    return copy;
}
@end

@implementation MOSAICRuntimeUpdateInfo
@end

@interface MosaicRuntimeUpdateService ()
@property(nonatomic, strong) NSURLSession* session;
@property(nonatomic, strong) NSMutableArray<MOSAICRuntimeSource*>* mutableSources;
@end

@implementation MosaicRuntimeUpdateService

+ (instancetype)sharedService {
    static MosaicRuntimeUpdateService* service;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ service = [[MosaicRuntimeUpdateService alloc] initPrivate]; });
    return service;
}

static NSError* MosaicRuntimeUpdateError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.runtime-update" code:code userInfo:@{
        NSLocalizedDescriptionKey : message ?: MOSAICL(@"errors.runtime_update")
    }];
}

static NSTimeInterval MosaicValidatedInterval(NSTimeInterval value) {
    if (!isfinite(value)) return kDefaultCheckInterval;
    return MIN(kMaximumCheckInterval, MAX(kMinimumCheckInterval, value));
}

static BOOL MosaicValidHTTPSURL(NSURL* url) {
    return url != nil && [url.scheme.lowercaseString isEqualToString:@"https"] && url.host.length > 0;
}

static std::filesystem::path MosaicRuntimeStoreRoot(void) {
    return std::filesystem::path(MOSAICRuntimePackageStoreRootURL().path.fileSystemRepresentation);
}

static NSURL* MosaicPublishedCompatibilityPackURL(NSString* packageID) {
    NSString* filename = [packageID stringByAppendingPathExtension:@"mosaicpack"];
    return [MOSAICCompatibilityPackActivationRootURL() URLByAppendingPathComponent:filename isDirectory:NO];
}

static BOOL MosaicValidateCompatibilityPackAtURL(NSURL* entryURL, NSError** error) {
    if (entryURL == nil || !entryURL.isFileURL) {
        if (error != nullptr) *error = MosaicRuntimeUpdateError(13, @"Entry compatibility pack non valida.");
        return NO;
    }
    mosaic::compatibility::SupportPack pack;
    mosaic::compatibility::SupportPackError packError = mosaic::compatibility::SupportPackError::None;
    const std::filesystem::path path(entryURL.path.fileSystemRepresentation);
    if (!mosaic::compatibility::SupportPack::load(path, pack, &packError)) {
        if (error != nullptr) {
            NSString* reason = [NSString stringWithUTF8String:
                mosaic::compatibility::supportPackErrorName(packError)];
            *error = MosaicRuntimeUpdateError(14,
                [NSString stringWithFormat:@"Compatibility pack non valido (%@).", reason ?: @"unknown"]);
        }
        return NO;
    }
    return YES;
}

static BOOL MosaicPublishCompatibilityPackAtURL(NSURL* entryURL, NSString* packageID,
                                                NSError** error) {
    if (!MosaicValidateCompatibilityPackAtURL(entryURL, error)) return NO;
    NSURL* rootURL = MOSAICCompatibilityPackActivationRootURL();
    if (![NSFileManager.defaultManager createDirectoryAtURL:rootURL
                                withIntermediateDirectories:YES attributes:nil error:error]) {
        return NO;
    }
    NSData* data = [NSData dataWithContentsOfURL:entryURL options:NSDataReadingMappedIfSafe error:error];
    if (data.length == 0) {
        if (error != nullptr && *error == nil)
            *error = MosaicRuntimeUpdateError(15, @"Compatibility pack attivo vuoto.");
        return NO;
    }
    return [data writeToURL:MosaicPublishedCompatibilityPackURL(packageID)
                    options:NSDataWritingAtomic error:error];
}

static void MosaicRemovePublishedCompatibilityPack(NSString* packageID) {
    [NSFileManager.defaultManager removeItemAtURL:MosaicPublishedCompatibilityPackURL(packageID)
                                            error:nil];
}

static BOOL MosaicRefreshPublishedPackage(mosaic::runtime::RuntimePackageStore& store,
                                          NSString* packageID, NSError** error) {
    mosaic::runtime::RuntimePackageManifest active;
    const auto manifestStatus = store.activeManifest(packageID.UTF8String ?: "", active);
    if (!manifestStatus) {
        MosaicRemovePublishedCompatibilityPack(packageID);
        return YES;
    }
    if (active.payload != mosaic::runtime::RuntimePackagePayload::CompatibilityPack) {
        MosaicRemovePublishedCompatibilityPack(packageID);
        return YES;
    }

    const auto artifact = mosaic::runtime::selectRuntimeArtifact(active, "ios", "arm64");
    if (!artifact.has_value()) {
        if (error != nullptr) *error = MosaicRuntimeUpdateError(16,
            @"Il compatibility pack attivo non contiene un artefatto iOS arm64.");
        return NO;
    }
    const std::filesystem::path entry =
        store.packageVersionRoot(active.packageID, active.version) / artifact->entryLibrary;
    NSURL* entryURL = [NSURL fileURLWithFileSystemRepresentation:entry.c_str()
                                               isDirectory:NO relativeToURL:nil];
    return MosaicPublishCompatibilityPackAtURL(entryURL, packageID, error);
}

static void MosaicRebuildCompatibilityActivationView(void) {
    mosaic::runtime::RuntimePackageStore store(MosaicRuntimeStoreRoot());
    if (!store.prepare()) return;

    NSMutableSet<NSString*>* expected = [NSMutableSet set];
    for (const std::string& packageIDValue : store.packageIDs()) {
        NSString* packageID = [NSString stringWithUTF8String:packageIDValue.c_str()];
        mosaic::runtime::RuntimePackageManifest active;
        if (!store.activeManifest(packageIDValue, active) ||
            active.payload != mosaic::runtime::RuntimePackagePayload::CompatibilityPack) {
            continue;
        }
        [expected addObject:[packageID stringByAppendingPathExtension:@"mosaicpack"]];
        NSError* publishError = nil;
        if (!MosaicRefreshPublishedPackage(store, packageID, &publishError)) {
            NSLog(@"[MosaicCompatibility] failed to publish %@: %@", packageID,
                  publishError.localizedDescription);
        }
    }

    NSURL* rootURL = MOSAICCompatibilityPackActivationRootURL();
    [NSFileManager.defaultManager createDirectoryAtURL:rootURL
                            withIntermediateDirectories:YES attributes:nil error:nil];
    NSArray<NSURL*>* current = [NSFileManager.defaultManager contentsOfDirectoryAtURL:rootURL
        includingPropertiesForKeys:nil options:NSDirectoryEnumerationSkipsHiddenFiles error:nil];
    for (NSURL* item in current) {
        if (![item.pathExtension isEqualToString:@"mosaicpack"] ||
            [expected containsObject:item.lastPathComponent]) continue;
        [NSFileManager.defaultManager removeItemAtURL:item error:nil];
    }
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
        _mutableSources = [NSMutableArray array];
        [self loadSources];
        MosaicRebuildCompatibilityActivationView();
    }
    return self;
}

- (instancetype)init { return [MosaicRuntimeUpdateService sharedService]; }

- (NSArray<MOSAICRuntimeSource*>*)sources {
    @synchronized(self) {
        NSMutableArray* copies = [NSMutableArray arrayWithCapacity:self.mutableSources.count];
        for (MOSAICRuntimeSource* source in self.mutableSources) [copies addObject:[source copy]];
        return [copies copy];
    }
}

- (NSDictionary*)dictionaryForSource:(MOSAICRuntimeSource*)source {
    NSMutableDictionary* dictionary = [@{
        @"id" : source.identifier ?: @"",
        @"name" : source.displayName ?: @"",
        @"url" : source.catalogURL.absoluteString ?: @"",
        @"enabled" : @(source.isEnabled),
        @"builtin" : @(source.isBuiltIn),
        @"interval" : @(MosaicValidatedInterval(source.checkInterval)),
    } mutableCopy];
    if (source.lastCheckedAt != nil) dictionary[@"lastChecked"] = @([source.lastCheckedAt timeIntervalSince1970]);
    if (source.lastError.length > 0) dictionary[@"lastError"] = source.lastError;
    return dictionary;
}

- (void)persistSourcesLocked {
    NSMutableArray* serialized = [NSMutableArray arrayWithCapacity:self.mutableSources.count];
    for (MOSAICRuntimeSource* source in self.mutableSources) [serialized addObject:[self dictionaryForSource:source]];
    [NSUserDefaults.standardUserDefaults setObject:serialized forKey:kSourcesDefaultsKey];
    [NSUserDefaults.standardUserDefaults removeObjectForKey:kCatalogSourceDefaultsKey];
    [NSUserDefaults.standardUserDefaults removeObjectForKey:kLegacyManifestSourceDefaultsKey];
}

- (nullable MOSAICRuntimeSource*)sourceFromDictionary:(NSDictionary*)dictionary {
    if (![dictionary isKindOfClass:NSDictionary.class]) return nil;
    NSString* identifier = [dictionary[@"id"] isKindOfClass:NSString.class] ? dictionary[@"id"] : @"";
    NSString* name = [dictionary[@"name"] isKindOfClass:NSString.class] ? dictionary[@"name"] : @"";
    NSString* urlText = [dictionary[@"url"] isKindOfClass:NSString.class] ? dictionary[@"url"] : @"";
    NSURL* url = [NSURL URLWithString:urlText];
    if (identifier.length == 0 || identifier.length > 128 || name.length == 0 || name.length > 80 || !MosaicValidHTTPSURL(url)) return nil;

    MOSAICRuntimeSource* source = [[MOSAICRuntimeSource alloc] init];
    source.identifier = identifier;
    source.displayName = name;
    source.catalogURL = url;
    source.enabled = dictionary[@"enabled"] == nil ? YES : [dictionary[@"enabled"] boolValue];
    source.builtIn = [dictionary[@"builtin"] boolValue];
    source.checkInterval = MosaicValidatedInterval([dictionary[@"interval"] doubleValue]);
    NSNumber* lastChecked = [dictionary[@"lastChecked"] isKindOfClass:NSNumber.class] ? dictionary[@"lastChecked"] : nil;
    if (lastChecked.doubleValue > 0) source.lastCheckedAt = [NSDate dateWithTimeIntervalSince1970:lastChecked.doubleValue];
    if ([dictionary[@"lastError"] isKindOfClass:NSString.class]) source.lastError = dictionary[@"lastError"];
    if (source.isBuiltIn) source.enabled = YES;
    return source;
}

- (void)loadSources {
    NSArray* stored = [NSUserDefaults.standardUserDefaults arrayForKey:kSourcesDefaultsKey];
    NSMutableSet<NSString*>* ids = [NSMutableSet set];
    NSMutableSet<NSString*>* urls = [NSMutableSet set];
    if ([stored isKindOfClass:NSArray.class]) {
        for (NSDictionary* dictionary in stored) {
            MOSAICRuntimeSource* source = [self sourceFromDictionary:dictionary];
            if (source == nil || [ids containsObject:source.identifier] || [urls containsObject:source.catalogURL.absoluteString]) continue;
            [ids addObject:source.identifier];
            [urls addObject:source.catalogURL.absoluteString];
            [self.mutableSources addObject:source];
            if (self.mutableSources.count >= kMaximumSources) break;
        }
    }

    if (self.mutableSources.count == 0) {
        NSString* legacy = [NSUserDefaults.standardUserDefaults stringForKey:kCatalogSourceDefaultsKey];
        if (legacy.length == 0) legacy = [NSUserDefaults.standardUserDefaults stringForKey:kLegacyManifestSourceDefaultsKey];
        NSURL* legacyURL = legacy.length > 0 ? [NSURL URLWithString:legacy] : nil;
        if (MosaicValidHTTPSURL(legacyURL)) {
            MOSAICRuntimeSource* source = [[MOSAICRuntimeSource alloc] init];
            source.identifier = NSUUID.UUID.UUIDString;
            source.displayName = @"Catalogo Mosaic";
            source.catalogURL = legacyURL;
            source.enabled = YES;
            source.builtIn = NO;
            source.checkInterval = kDefaultCheckInterval;
            [self.mutableSources addObject:source];
        }
    }
}

- (NSURL* _Nullable)catalogSourceURL { return self.sources.firstObject.catalogURL; }

- (void)setCatalogSourceURL:(NSURL* _Nullable)catalogSourceURL {
    if (catalogSourceURL == nil) return;
    @synchronized(self) {
        if (self.mutableSources.count > 0) {
            MOSAICRuntimeSource* first = self.mutableSources.firstObject;
            if (!first.isBuiltIn && MosaicValidHTTPSURL(catalogSourceURL)) first.catalogURL = catalogSourceURL;
        } else if (MosaicValidHTTPSURL(catalogSourceURL)) {
            MOSAICRuntimeSource* source = [[MOSAICRuntimeSource alloc] init];
            source.identifier = NSUUID.UUID.UUIDString;
            source.displayName = @"Catalogo Mosaic";
            source.catalogURL = catalogSourceURL;
            source.enabled = YES;
            source.checkInterval = kDefaultCheckInterval;
            [self.mutableSources addObject:source];
        }
        [self persistSourcesLocked];
    }
}

- (void)ensureBuiltInSourceWithName:(NSString*)name catalogURL:(NSURL*)catalogURL {
    if (!MosaicValidHTTPSURL(catalogURL)) return;
    @synchronized(self) {
        MOSAICRuntimeSource* builtIn = nil;
        for (MOSAICRuntimeSource* source in self.mutableSources) {
            if (source.isBuiltIn) { builtIn = source; break; }
        }
        if (builtIn == nil) {
            builtIn = [[MOSAICRuntimeSource alloc] init];
            builtIn.identifier = @"dev.mosaic.source.official";
            builtIn.builtIn = YES;
            builtIn.checkInterval = kDefaultCheckInterval;
            [self.mutableSources insertObject:builtIn atIndex:0];
        } else if ([self.mutableSources indexOfObjectIdenticalTo:builtIn] != 0) {
            [self.mutableSources removeObjectIdenticalTo:builtIn];
            [self.mutableSources insertObject:builtIn atIndex:0];
        }
        builtIn.displayName = name.length > 0 ? name : @"Mosaic Official";
        builtIn.catalogURL = catalogURL;
        builtIn.enabled = YES;
        builtIn.builtIn = YES;
        [self persistSourcesLocked];
    }
}

- (MOSAICRuntimeSource* _Nullable)addSourceWithName:(NSString*)name
                                catalogURL:(NSURL*)catalogURL
                             checkInterval:(NSTimeInterval)checkInterval
                                     error:(NSError**)error {
    NSString* trimmed = [name stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (trimmed.length == 0 || trimmed.length > 80 || !MosaicValidHTTPSURL(catalogURL)) {
        if (error != nullptr) *error = MosaicRuntimeUpdateError(70, @"Nome o URL HTTPS della sorgente non validi.");
        return nil;
    }
    @synchronized(self) {
        if (self.mutableSources.count >= kMaximumSources) {
            if (error != nullptr) *error = MosaicRuntimeUpdateError(71, @"Hai raggiunto il limite di sorgenti configurabili.");
            return nil;
        }
        for (MOSAICRuntimeSource* existing in self.mutableSources) {
            if ([existing.catalogURL.absoluteString isEqualToString:catalogURL.absoluteString]) {
                if (error != nullptr) *error = MosaicRuntimeUpdateError(72, @"Questa sorgente è già configurata.");
                return nil;
            }
        }
        MOSAICRuntimeSource* source = [[MOSAICRuntimeSource alloc] init];
        source.identifier = NSUUID.UUID.UUIDString;
        source.displayName = trimmed;
        source.catalogURL = catalogURL;
        source.enabled = YES;
        source.builtIn = NO;
        source.checkInterval = MosaicValidatedInterval(checkInterval);
        [self.mutableSources addObject:source];
        [self persistSourcesLocked];
        return [source copy];
    }
}

- (BOOL)updateSource:(MOSAICRuntimeSource*)source error:(NSError**)error {
    if (source.identifier.length == 0 || source.displayName.length == 0 ||
        source.displayName.length > 80 || !MosaicValidHTTPSURL(source.catalogURL)) {
        if (error != nullptr) *error = MosaicRuntimeUpdateError(73, @"Configurazione sorgente non valida.");
        return NO;
    }
    @synchronized(self) {
        NSUInteger index = [self.mutableSources indexOfObjectPassingTest:^BOOL(MOSAICRuntimeSource* value, NSUInteger idx, BOOL* stop) {
            (void)idx; (void)stop;
            return [value.identifier isEqualToString:source.identifier];
        }];
        if (index == NSNotFound) {
            if (error != nullptr) *error = MosaicRuntimeUpdateError(74, @"Sorgente non trovata.");
            return NO;
        }
        MOSAICRuntimeSource* existing = self.mutableSources[index];
        for (MOSAICRuntimeSource* other in self.mutableSources) {
            if (other != existing && [other.catalogURL.absoluteString isEqualToString:source.catalogURL.absoluteString]) {
                if (error != nullptr) *error = MosaicRuntimeUpdateError(75, @"Un'altra sorgente usa già questo URL.");
                return NO;
            }
        }
        if (existing.isBuiltIn) {
            existing.checkInterval = MosaicValidatedInterval(source.checkInterval);
            existing.enabled = YES;
        } else {
            existing.displayName = source.displayName;
            existing.catalogURL = source.catalogURL;
            existing.enabled = source.isEnabled;
            existing.checkInterval = MosaicValidatedInterval(source.checkInterval);
        }
        [self persistSourcesLocked];
        return YES;
    }
}

- (BOOL)removeSourceIdentifier:(NSString*)identifier error:(NSError**)error {
    @synchronized(self) {
        NSUInteger index = [self.mutableSources indexOfObjectPassingTest:^BOOL(MOSAICRuntimeSource* value, NSUInteger idx, BOOL* stop) {
            (void)idx; (void)stop;
            return [value.identifier isEqualToString:identifier];
        }];
        if (index == NSNotFound) return YES;
        if (self.mutableSources[index].isBuiltIn) {
            if (error != nullptr) *error = MosaicRuntimeUpdateError(76, @"La sorgente ufficiale Mosaic non può essere rimossa.");
            return NO;
        }
        [self.mutableSources removeObjectAtIndex:index];
        [self persistSourcesLocked];
        return YES;
    }
}

static NSString* MosaicSHA256Hex(NSData* data) {
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(data.bytes, (CC_LONG)data.length, digest);
    NSMutableString* result = [NSMutableString stringWithCapacity:CC_SHA256_DIGEST_LENGTH * 2];
    for (NSUInteger index = 0; index < CC_SHA256_DIGEST_LENGTH; ++index) [result appendFormat:@"%02x", digest[index]];
    return result;
}

static BOOL MosaicSignRuntimeTree(NSURL* rootURL, NSString* packageID,
                                  NSString* requiredEntry, NSError** error) {
    MOSAICSigningIdentity* identity = MOSAICLoadIdentityForGuests(error);
    if (identity == nil) return NO;
    NSString* canonicalRoot = rootURL.URLByStandardizingPath.path;
    if (![canonicalRoot hasSuffix:@"/"]) canonicalRoot = [canonicalRoot stringByAppendingString:@"/"];
    __block BOOL requiredEntrySigned = NO;
    NSDirectoryEnumerator<NSURL*>* enumerator = [NSFileManager.defaultManager
        enumeratorAtURL:rootURL includingPropertiesForKeys:@[ NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey ]
        options:NSDirectoryEnumerationSkipsHiddenFiles errorHandler:^BOOL(NSURL* url, NSError* enumerationError) {
            (void)url;
            if (error != nullptr && *error == nil) *error = enumerationError;
            return NO;
        }];
    NSUInteger signedCount = 0;
    for (NSURL* fileURL in enumerator) {
        @autoreleasepool {
            NSNumber* regular = nil; NSNumber* symbolic = nil;
            [fileURL getResourceValue:&regular forKey:NSURLIsRegularFileKey error:nil];
            [fileURL getResourceValue:&symbolic forKey:NSURLIsSymbolicLinkKey error:nil];
            if (!regular.boolValue || symbolic.boolValue) continue;
            NSString* standardized = fileURL.URLByStandardizingPath.path;
            NSString* relative = [standardized hasPrefix:canonicalRoot]
                ? [standardized substringFromIndex:canonicalRoot.length] : @"";
            const BOOL isRequiredEntry = [relative isEqualToString:requiredEntry];
            NSData* image = [NSData dataWithContentsOfURL:fileURL options:NSDataReadingMappedIfSafe error:nil];
            if (image.length < sizeof(struct mach_header_64)) {
                if (isRequiredEntry && error != nullptr) *error = MosaicRuntimeUpdateError(8, @"L'entry provider non è un Mach-O ARM64 valido.");
                if (isRequiredEntry) return NO;
                continue;
            }
            NSError* parseError = nil;
            MOSAICMachOInfo* info = MOSAICParseMachO(image, &parseError);
            if (info == nil) {
                if (isRequiredEntry && error != nullptr) *error = parseError ?: MosaicRuntimeUpdateError(8, @"L'entry provider non è un Mach-O ARM64 supportato.");
                if (isRequiredEntry) return NO;
                continue;
            }
            NSError* patchError = nil; NSData* patched = nil;
            const BOOL isNativeImage =
                info.filetype == MH_DYLIB || info.filetype == MH_BUNDLE;
            // The manifest entry is a native Mosaic runtime provider loaded by
            // the host. Keep its Foundation/Security/libSystem install names
            // native; compatibility rewrites target guest images in AOT
            // runners and make host-side dlopen fail when those runner-only
            // frameworks are not in the host rpath.
            if (isNativeImage) patched = image;
            else if (info.filetype == MH_EXECUTE) patched = MOSAICPatchGuestMachO(image, fileURL.lastPathComponent, &patchError);
            else {
                if (isRequiredEntry && error != nullptr) *error = MosaicRuntimeUpdateError(9, @"Tipo Mach-O dell'entry provider non caricabile.");
                if (isRequiredEntry) return NO;
                continue;
            }
            if (patched == nil) {
                if (error != nullptr) *error = patchError ?: MosaicRuntimeUpdateError(10, @"Patch Mach-O runtime fallita.");
                return NO;
            }
            NSString* signingIdentifier = [NSString stringWithFormat:@"%@.%lu", packageID, (unsigned long)signedCount];
            // Runtime providers execute patched package commands in the host
            // process. Sign every resulting dylib for that process; attaching
            // runner entitlements makes host-side dlopen fail AMFI validation.
            NSData* signedImage = MOSAICSignNativeMachO(
                patched, identity, signingIdentifier, &patchError);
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
        if (error != nullptr) *error = MosaicRuntimeUpdateError(20,
            [NSString stringWithUTF8String:parseStatus.message.c_str()] ?: @"Manifest package non valido.");
        return nil;
    }
    const auto artifact = mosaic::runtime::selectRuntimeArtifact(manifest, "ios", "arm64");
    if (!artifact.has_value()) {
        if (error != nullptr) *error = MosaicRuntimeUpdateError(21, @"Nessun artefatto iOS arm64 nel manifest.");
        return nil;
    }
    NSURL* artifactURL = [NSURL URLWithString:[NSString stringWithUTF8String:artifact->url.c_str()]];
    if (!MosaicValidHTTPSURL(artifactURL)) {
        if (error != nullptr) *error = MosaicRuntimeUpdateError(22, @"L'artefatto package deve usare HTTPS.");
        return nil;
    }
    MOSAICRuntimeUpdateInfo* info = [[MOSAICRuntimeUpdateInfo alloc] init];
    info.packageID = [NSString stringWithUTF8String:manifest.packageID.c_str()];
    if (!manifest.displayName.empty()) info.displayName = [NSString stringWithUTF8String:manifest.displayName.c_str()];
    else {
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
    info.summary = manifest.summary.empty() ? @"" : [NSString stringWithUTF8String:manifest.summary.c_str()];
    info.availableVersion = [NSString stringWithUTF8String:manifest.version.c_str()];
    info.installedVersion = [self activeVersionForPackageID:info.packageID];
    info.manifestText = manifestText;
    info.manifestURL = sourceURL;
    info.artifactURL = artifactURL;
    info.artifactSHA256 = [NSString stringWithUTF8String:artifact->sha256.c_str()];
    info.artifactEntry = [NSString stringWithUTF8String:artifact->entryLibrary.c_str()];
    info.artifactSize = artifact->size;
    info.payloadKind = manifest.payload == mosaic::runtime::RuntimePackagePayload::CompatibilityPack
        ? MOSAICRuntimePayloadKindCompatibilityPack : MOSAICRuntimePayloadKindNativeProvider;
    info.updateAvailable = info.installedVersion == nil ||
        mosaic::runtime::compareRuntimeVersions(info.availableVersion.UTF8String,
                                                info.installedVersion.UTF8String) > 0;
    info.sourceIdentifier = @"";
    info.sourceName = @"";
    return info;
}

- (void)checkManifestURL:(NSURL*)manifestURL
              completion:(void (^)(MOSAICRuntimeUpdateInfo* _Nullable, NSError* _Nullable))completion {
    [self checkManifestURL:manifestURL source:nil priority:NSUIntegerMax completion:completion];
}

- (void)checkManifestURL:(NSURL*)manifestURL source:(MOSAICRuntimeSource* _Nullable)source
                priority:(NSUInteger)priority
              completion:(void (^)(MOSAICRuntimeUpdateInfo* _Nullable, NSError* _Nullable))completion {
    if (!MosaicValidHTTPSURL(manifestURL)) {
        dispatch_async(dispatch_get_main_queue(), ^{ completion(nil, MosaicRuntimeUpdateError(23, @"Il manifest package deve usare HTTPS.")); });
        return;
    }
    [[self.session dataTaskWithURL:manifestURL completionHandler:^(NSData* data, NSURLResponse* response, NSError* networkError) {
        if (networkError != nil || data.length == 0) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(nil, networkError ?: MosaicRuntimeUpdateError(24, @"Manifest package vuoto.")); });
            return;
        }
        NSHTTPURLResponse* http = (NSHTTPURLResponse*)response;
        if ([http isKindOfClass:NSHTTPURLResponse.class] && (http.statusCode < 200 || http.statusCode >= 300)) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(nil, MosaicRuntimeUpdateError(25, @"La sorgente package ha restituito un errore HTTP.")); });
            return;
        }
        NSString* manifestText = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
        NSError* parseError = nil;
        MOSAICRuntimeUpdateInfo* info = manifestText.length > 0 ? [self infoForManifestText:manifestText sourceURL:manifestURL error:&parseError] : nil;
        if (info != nil && source != nil) {
            info.sourceIdentifier = source.identifier;
            info.sourceName = source.displayName;
            info.sourcePriority = priority;
        }
        dispatch_async(dispatch_get_main_queue(), ^{ completion(info, parseError ?: (info == nil ? MosaicRuntimeUpdateError(26, @"Manifest package non UTF-8.") : nil)); });
    }] resume];
}

- (NSArray<NSURL*>*)manifestURLsFromCatalogText:(NSString*)text sourceURL:(NSURL*)sourceURL error:(NSError**)error {
    NSMutableArray<NSURL*>* urls = [NSMutableArray array];
    BOOL sawCatalogSchema = NO;
    for (NSString* rawLine in [text componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet]) {
        NSString* line = [rawLine stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        if (line.length == 0 || [line hasPrefix:@"#"]) continue;
        if ([line isEqualToString:@"catalog_schema=1"]) { sawCatalogSchema = YES; continue; }
        if (![line hasPrefix:@"manifest="]) continue;
        NSURL* url = [NSURL URLWithString:[line substringFromIndex:@"manifest=".length] relativeToURL:sourceURL].absoluteURL;
        if (!MosaicValidHTTPSURL(url)) {
            if (error != nullptr) *error = MosaicRuntimeUpdateError(27, @"Il catalogo contiene un manifest non HTTPS.");
            return @[];
        }
        [urls addObject:url];
        if (urls.count > kMaximumCatalogManifests) {
            if (error != nullptr) *error = MosaicRuntimeUpdateError(28, @"Il catalogo contiene troppi manifest.");
            return @[];
        }
    }
    if (!sawCatalogSchema || urls.count == 0) {
        if (error != nullptr) *error = MosaicRuntimeUpdateError(29, @"Catalogo package non valido o vuoto.");
        return @[];
    }
    return urls;
}

- (void)checkSource:(MOSAICRuntimeSource*)source priority:(NSUInteger)priority
          completion:(void (^)(NSArray<MOSAICRuntimeUpdateInfo*>*, NSError* _Nullable))completion {
    NSURL* sourceURL = source.catalogURL;
    [[self.session dataTaskWithURL:sourceURL completionHandler:^(NSData* data, NSURLResponse* response, NSError* networkError) {
        if (networkError != nil || data.length == 0 || data.length > kMaximumCatalogBytes) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(@[], networkError ?: MosaicRuntimeUpdateError(31, @"Catalogo package vuoto o troppo grande.")); });
            return;
        }
        NSHTTPURLResponse* http = (NSHTTPURLResponse*)response;
        if ([http isKindOfClass:NSHTTPURLResponse.class] && (http.statusCode < 200 || http.statusCode >= 300)) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(@[], MosaicRuntimeUpdateError(32, @"La sorgente catalogo ha restituito un errore HTTP.")); });
            return;
        }
        NSString* text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
        if (text.length == 0) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(@[], MosaicRuntimeUpdateError(33, @"Catalogo package non UTF-8.")); });
            return;
        }
        if ([text rangeOfString:@"\nid="].location != NSNotFound || [text hasPrefix:@"id="]) {
            NSError* parseError = nil;
            MOSAICRuntimeUpdateInfo* info = [self infoForManifestText:text sourceURL:sourceURL error:&parseError];
            if (info != nil) {
                info.sourceIdentifier = source.identifier;
                info.sourceName = source.displayName;
                info.sourcePriority = priority;
            }
            dispatch_async(dispatch_get_main_queue(), ^{ completion(info != nil ? @[ info ] : @[], parseError); });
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
            [self checkManifestURL:manifestURL source:source priority:priority completion:^(MOSAICRuntimeUpdateInfo* info, NSError* error) {
                @synchronized(results) {
                    if (info != nil) [results addObject:info];
                    if (firstError == nil && error != nil) firstError = error;
                }
                dispatch_group_leave(group);
            }];
        }
        dispatch_group_notify(group, dispatch_get_main_queue(), ^{
            NSMutableDictionary<NSString*, MOSAICRuntimeUpdateInfo*>* newest = [NSMutableDictionary dictionary];
            for (MOSAICRuntimeUpdateInfo* info in results) {
                MOSAICRuntimeUpdateInfo* previous = newest[info.packageID];
                if (previous == nil || mosaic::runtime::compareRuntimeVersions(
                        info.availableVersion.UTF8String, previous.availableVersion.UTF8String) > 0) newest[info.packageID] = info;
            }
            completion(newest.allValues, newest.count == 0 ? firstError : nil);
        });
    }] resume];
}

- (NSArray<MOSAICRuntimeUpdateInfo*>*)mergeSourceResults:(NSArray<NSArray<MOSAICRuntimeUpdateInfo*>*>*)sourceResults {
    NSMutableDictionary<NSString*, MOSAICRuntimeUpdateInfo*>* selected = [NSMutableDictionary dictionary];
    for (NSArray<MOSAICRuntimeUpdateInfo*>* results in sourceResults) {
        for (MOSAICRuntimeUpdateInfo* info in results) if (selected[info.packageID] == nil) selected[info.packageID] = info;
    }
    NSArray* values = selected.allValues;
    return [values sortedArrayUsingComparator:^NSComparisonResult(MOSAICRuntimeUpdateInfo* left, MOSAICRuntimeUpdateInfo* right) {
        return [left.displayName localizedCaseInsensitiveCompare:right.displayName];
    }];
}

- (void)recordSource:(MOSAICRuntimeSource*)source success:(BOOL)success error:(NSError* _Nullable)error {
    @synchronized(self) {
        for (MOSAICRuntimeSource* stored in self.mutableSources) {
            if (![stored.identifier isEqualToString:source.identifier]) continue;
            if (success) {
                stored.lastCheckedAt = NSDate.date;
                stored.lastError = nil;
            } else {
                stored.lastError = error.localizedDescription ?: @"Controllo sorgente fallito.";
            }
            break;
        }
        [self persistSourcesLocked];
    }
}

- (void)checkSources:(NSArray<MOSAICRuntimeSource*>*)sources
          completion:(void (^)(NSArray<MOSAICRuntimeUpdateInfo*>*, NSArray<NSError*>*))completion {
    if (sources.count == 0) {
        dispatch_async(dispatch_get_main_queue(), ^{ completion(@[], @[]); });
        return;
    }
    dispatch_group_t group = dispatch_group_create();
    NSMutableArray* resultSlots = [NSMutableArray arrayWithCapacity:sources.count];
    for (NSUInteger index = 0; index < sources.count; ++index) [resultSlots addObject:@[]];
    NSMutableArray<NSError*>* errors = [NSMutableArray array];
    for (NSUInteger index = 0; index < sources.count; ++index) {
        MOSAICRuntimeSource* source = sources[index];
        dispatch_group_enter(group);
        [self checkSource:source priority:index completion:^(NSArray<MOSAICRuntimeUpdateInfo*>* infos, NSError* error) {
            @synchronized(resultSlots) { resultSlots[index] = infos ?: @[]; if (error != nil) [errors addObject:error]; }
            [self recordSource:source success:(error == nil) error:error];
            dispatch_group_leave(group);
        }];
    }
    dispatch_group_notify(group, dispatch_get_main_queue(), ^{ completion([self mergeSourceResults:resultSlots], [errors copy]); });
}

- (void)checkForUpdatesWithCompletion:(void (^)(NSArray<MOSAICRuntimeUpdateInfo*>*, NSError* _Nullable))completion {
    NSMutableArray* enabled = [NSMutableArray array];
    for (MOSAICRuntimeSource* source in self.sources) if (source.isEnabled) [enabled addObject:source];
    if (enabled.count == 0) {
        dispatch_async(dispatch_get_main_queue(), ^{ completion(@[], MosaicRuntimeUpdateError(30, @"Non ci sono sorgenti package abilitate.")); });
        return;
    }
    [self checkSources:enabled completion:^(NSArray<MOSAICRuntimeUpdateInfo*>* infos, NSArray<NSError*>* errors) {
        completion(infos, infos.count == 0 ? errors.firstObject : nil);
    }];
}

- (void)checkDueSourcesWithCompletion:(void (^)(NSArray<MOSAICRuntimeUpdateInfo*>*, NSArray<NSError*>*))completion {
    NSDate* now = NSDate.date;
    NSMutableArray* due = [NSMutableArray array];
    for (MOSAICRuntimeSource* source in self.sources) {
        if (!source.isEnabled) continue;
        if (source.lastCheckedAt == nil || [now timeIntervalSinceDate:source.lastCheckedAt] >= MosaicValidatedInterval(source.checkInterval)) [due addObject:source];
    }
    [self checkSources:due completion:completion];
}

- (NSDate* _Nullable)nextPeriodicCheckDate {
    NSDate* earliest = nil;
    NSDate* now = NSDate.date;
    for (MOSAICRuntimeSource* source in self.sources) {
        if (!source.isEnabled) continue;
        NSDate* due = source.lastCheckedAt == nil ? now : [source.lastCheckedAt dateByAddingTimeInterval:MosaicValidatedInterval(source.checkInterval)];
        if (earliest == nil || [due compare:earliest] == NSOrderedAscending) earliest = due;
    }
    return earliest;
}

- (void)installUpdate:(MOSAICRuntimeUpdateInfo*)info completion:(void (^)(NSError* _Nullable))completion {
    if (info == nil || !MosaicValidHTTPSURL(info.artifactURL)) {
        completion(MosaicRuntimeUpdateError(40, @"Artefatto package non valido."));
        return;
    }
    [[self.session downloadTaskWithURL:info.artifactURL completionHandler:^(NSURL* temporaryURL, NSURLResponse* response, NSError* networkError) {
        if (networkError != nil || temporaryURL == nil) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(networkError ?: MosaicRuntimeUpdateError(41, @"Download package fallito.")); });
            return;
        }
        NSHTTPURLResponse* http = (NSHTTPURLResponse*)response;
        if ([http isKindOfClass:NSHTTPURLResponse.class] && (http.statusCode < 200 || http.statusCode >= 300)) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(42, @"Download package: errore HTTP.")); });
            return;
        }
        NSData* archiveData = [NSData dataWithContentsOfURL:temporaryURL options:NSDataReadingMappedIfSafe error:nil];
        if (archiveData.length == 0 || (info.artifactSize > 0 && archiveData.length != info.artifactSize)) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(43, @"Dimensione package non valida.")); });
            return;
        }
        if ([MosaicSHA256Hex(archiveData) caseInsensitiveCompare:info.artifactSHA256] != NSOrderedSame) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(44, @"SHA-256 del package non corrisponde al manifest.")); });
            return;
        }
        mosaic::runtime::RuntimePackageManifest manifest;
        const auto parseStatus = mosaic::runtime::parseRuntimePackageManifest(info.manifestText.UTF8String, manifest);
        if (!parseStatus || manifest.packageID != (info.packageID.UTF8String ?: "") || manifest.version != (info.availableVersion.UTF8String ?: "")) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(45, @"Manifest package cambiato o non coerente con l'update selezionato.")); });
            return;
        }
        const auto artifact = mosaic::runtime::selectRuntimeArtifact(manifest, "ios", "arm64");
        if (!artifact.has_value() || artifact->url != (info.artifactURL.absoluteString.UTF8String ?: "") || artifact->sha256 != (info.artifactSHA256.UTF8String ?: "")) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(46, @"Artefatto package non coerente col manifest verificato.")); });
            return;
        }
        mosaic::runtime::RuntimePackageStore store(MosaicRuntimeStoreRoot());
        const auto prepareStatus = store.prepare();
        if (!prepareStatus) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(47, @"Impossibile preparare lo store package.")); });
            return;
        }
        const auto stagingPath = store.createStagingPath(manifest.packageID, manifest.version);
        if (stagingPath.empty()) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(48, @"Percorso staging package non valido.")); });
            return;
        }
        NSURL* stagingURL = [NSURL fileURLWithFileSystemRepresentation:stagingPath.c_str() isDirectory:YES relativeToURL:nil];
        NSError* extractionError = nil;
        if ([MosaicZip extractArchiveAtURL:temporaryURL toDirectory:stagingURL error:&extractionError] == nil) {
            [NSFileManager.defaultManager removeItemAtURL:stagingURL error:nil];
            dispatch_async(dispatch_get_main_queue(), ^{ completion(extractionError ?: MosaicRuntimeUpdateError(49, @"Estrazione package fallita.")); });
            return;
        }
        NSString* entryRelative = [NSString stringWithUTF8String:artifact->entryLibrary.c_str()];
        NSURL* entryURL = [stagingURL URLByAppendingPathComponent:entryRelative];
        if (![NSFileManager.defaultManager fileExistsAtPath:entryURL.path]) {
            [NSFileManager.defaultManager removeItemAtURL:stagingURL error:nil];
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(50, @"Entry dichiarata assente nel package.")); });
            return;
        }

        NSError* payloadError = nil;
        if (manifest.payload == mosaic::runtime::RuntimePackagePayload::CompatibilityPack) {
            if (!MosaicValidateCompatibilityPackAtURL(entryURL, &payloadError)) {
                [NSFileManager.defaultManager removeItemAtURL:stagingURL error:nil];
                dispatch_async(dispatch_get_main_queue(), ^{ completion(payloadError); });
                return;
            }
        } else if (!MosaicSignRuntimeTree(stagingURL, info.packageID, entryRelative, &payloadError)) {
            [NSFileManager.defaultManager removeItemAtURL:stagingURL error:nil];
            dispatch_async(dispatch_get_main_queue(), ^{ completion(payloadError ?: MosaicRuntimeUpdateError(51, @"Firma runtime fallita.")); });
            return;
        }

        const auto installStatus = store.installVerified(manifest, stagingPath);
        if (!installStatus) {
            [NSFileManager.defaultManager removeItemAtURL:stagingURL error:nil];
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(52, [NSString stringWithUTF8String:installStatus.message.c_str()] ?: @"Installazione package fallita.")); });
            return;
        }
        const auto activationStatus = store.activate(manifest.packageID, manifest.version);
        if (!activationStatus) {
            dispatch_async(dispatch_get_main_queue(), ^{ completion(MosaicRuntimeUpdateError(53, [NSString stringWithUTF8String:activationStatus.message.c_str()] ?: @"Attivazione package fallita.")); });
            return;
        }

        NSError* publishError = nil;
        if (!MosaicRefreshPublishedPackage(store, info.packageID, &publishError)) {
            (void)store.rollback(manifest.packageID);
            NSError* restoreError = nil;
            (void)MosaicRefreshPublishedPackage(store, info.packageID, &restoreError);
            dispatch_async(dispatch_get_main_queue(), ^{ completion(publishError ?: MosaicRuntimeUpdateError(54, @"Attivazione compatibility pack fallita.")); });
            return;
        }
        dispatch_async(dispatch_get_main_queue(), ^{ completion(nil); });
    }] resume];
}

- (BOOL)rollbackPackageID:(NSString*)packageID error:(NSError**)error {
    mosaic::runtime::RuntimePackageStore store(MosaicRuntimeStoreRoot());
    const auto status = store.rollback(packageID.UTF8String ?: "");
    if (!status) {
        if (error != nullptr) *error = MosaicRuntimeUpdateError(60,
            [NSString stringWithUTF8String:status.message.c_str()] ?: @"Rollback package fallito.");
        return NO;
    }
    NSError* publishError = nil;
    if (!MosaicRefreshPublishedPackage(store, packageID, &publishError)) {
        if (error != nullptr) *error = publishError;
        return NO;
    }
    return YES;
}

@end

NS_ASSUME_NONNULL_END