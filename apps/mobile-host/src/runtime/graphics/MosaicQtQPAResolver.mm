/*
 * Mosaic — on-demand Qt QPA resolver.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicQtQPAResolver.h"

#import <CommonCrypto/CommonDigest.h>
#import <mach-o/fat.h>
#import <mach-o/loader.h>
#import <mach/machine.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <strings.h>

namespace {

static NSString* const kDefaultCatalog =
    @"https://raw.githubusercontent.com/CTRLZer0/Mosaic-Packages/main/qpa/catalog-v1.json";
static const NSUInteger kMaximumCatalogBytes = 2 * 1024 * 1024;
static const NSUInteger kMaximumArtifactBytes = 8 * 1024 * 1024;

static NSError* ResolverError(NSInteger code, NSString* description) {
    return [NSError errorWithDomain:@"dev.mosaic.qt-qpa-resolver" code:code
                           userInfo:@{NSLocalizedDescriptionKey: description ?: @"Qt QPA resolver error"}];
}

static NSArray<NSString*>* NormalizeFeatures(NSArray<NSString*>* features) {
    static NSArray<NSString*>* order;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        order = @[@"vulkan", @"opengl", @"clipboard", @"draganddrop",
                  @"accessibility", @"sessionmanager"];
    });
    NSSet* supplied = [NSSet setWithArray:features ?: @[]];
    NSMutableArray<NSString*>* normalized = [NSMutableArray array];
    for (NSString* feature in order) {
        if ([supplied containsObject:feature]) [normalized addObject:feature];
    }
    return normalized;
}

static NSString* ProfileName(NSArray<NSString*>* disabled) {
    if (disabled.count == 0) return @"standard";
    if (disabled.count == 1)
        return [NSString stringWithFormat:@"%@-off", disabled.firstObject];
    return [@"off-" stringByAppendingString:[disabled componentsJoinedByString:@"-"]];
}

static NSString* SHA256Hex(NSData* data) {
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(data.bytes, (CC_LONG)data.length, digest);
    NSMutableString* result = [NSMutableString stringWithCapacity:CC_SHA256_DIGEST_LENGTH * 2];
    for (NSUInteger index = 0; index < CC_SHA256_DIGEST_LENGTH; ++index)
        [result appendFormat:@"%02x", digest[index]];
    return result;
}

static BOOL IsArm64Dylib(NSData* data) {
    if (data.length < sizeof(mach_header_64)) return NO;
    const auto* header = static_cast<const mach_header_64*>(data.bytes);
    return header->magic == MH_MAGIC_64 && header->cputype == CPU_TYPE_ARM64 &&
           (header->filetype == MH_DYLIB || header->filetype == MH_BUNDLE);
}

static BOOL IsSafeVersion(NSString* version) {
    if (version.length < 3 || version.length > 32) return NO;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:@"0123456789."];
    return [version rangeOfCharacterFromSet:allowed.invertedSet].location == NSNotFound;
}

static BOOL HTTPSURL(NSURL* url) {
    return url != nil && [url.scheme.lowercaseString isEqualToString:@"https"] && url.host.length > 0;
}

static BOOL FeatureArraysEqual(NSArray* lhs, NSArray* rhs) {
    return [NormalizeFeatures(lhs) isEqualToArray:NormalizeFeatures(rhs)];
}

static NSData* FetchData(NSURL* url, NSUInteger maximumBytes, NSError** error) {
    if (!HTTPSURL(url)) {
        if (error != nullptr) *error = ResolverError(10, @"Qt QPA source must use HTTPS.");
        return nil;
    }
    NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:url
        cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:20.0];
    [request setValue:@"Mosaic-QPA-Resolver/1" forHTTPHeaderField:@"User-Agent"];
    NSURLSessionConfiguration* configuration = NSURLSessionConfiguration.ephemeralSessionConfiguration;
    configuration.timeoutIntervalForRequest = 20.0;
    configuration.timeoutIntervalForResource = 25.0;
    NSURLSession* session = [NSURLSession sessionWithConfiguration:configuration];
    dispatch_semaphore_t semaphore = dispatch_semaphore_create(0);
    __block NSData* responseData = nil;
    __block NSURLResponse* responseObject = nil;
    __block NSError* responseError = nil;
    NSURLSessionDataTask* task = [session dataTaskWithRequest:request completionHandler:
        ^(NSData* data, NSURLResponse* response, NSError* taskError) {
            responseData = data;
            responseObject = response;
            responseError = taskError;
            dispatch_semaphore_signal(semaphore);
        }];
    [task resume];
    const long wait = dispatch_semaphore_wait(semaphore,
        dispatch_time(DISPATCH_TIME_NOW, (int64_t)(26.0 * NSEC_PER_SEC)));
    [session finishTasksAndInvalidate];
    if (wait != 0) {
        [task cancel];
        if (error != nullptr) *error = ResolverError(11, @"Qt QPA download timed out.");
        return nil;
    }
    if (responseError != nil) {
        if (error != nullptr) *error = responseError;
        return nil;
    }
    NSHTTPURLResponse* http = [responseObject isKindOfClass:NSHTTPURLResponse.class]
        ? (NSHTTPURLResponse*)responseObject : nil;
    if (http == nil || http.statusCode < 200 || http.statusCode >= 300) {
        if (error != nullptr) *error = ResolverError(12, [NSString stringWithFormat:
            @"Qt QPA source returned HTTP %ld.", (long)http.statusCode]);
        return nil;
    }
    if (responseData.length == 0 || responseData.length > maximumBytes) {
        if (error != nullptr) *error = ResolverError(13, @"Qt QPA response size is invalid.");
        return nil;
    }
    return responseData;
}

static NSURL* CacheRoot(void) {
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSURL* group = [fileManager containerURLForSecurityApplicationGroupIdentifier:@"group.dev.mosaic.vfs"];
    if (group != nil)
        return [group URLByAppendingPathComponent:@"MosaicQPA/Cache" isDirectory:YES];
    NSURL* applicationSupport = [fileManager URLForDirectory:NSApplicationSupportDirectory
        inDomain:NSUserDomainMask appropriateForURL:nil create:YES error:nil];
    return [applicationSupport URLByAppendingPathComponent:@"Mosaic/QPA/Cache" isDirectory:YES];
}

static NSURL* CacheDirectory(NSString* version, NSArray<NSString*>* disabled) {
    return [[CacheRoot() URLByAppendingPathComponent:version isDirectory:YES]
            URLByAppendingPathComponent:ProfileName(disabled) isDirectory:YES];
}

static NSData* ValidCachedArtifact(NSString* version, NSArray<NSString*>* disabled) {
    NSURL* directory = CacheDirectory(version, disabled);
    NSURL* binaryURL = [directory URLByAppendingPathComponent:@"libqmosaic.dylib"];
    NSURL* metadataURL = [directory URLByAppendingPathComponent:@"metadata.json"];
    NSData* metadataData = [NSData dataWithContentsOfURL:metadataURL];
    NSDictionary* metadata = metadataData != nil
        ? [NSJSONSerialization JSONObjectWithData:metadataData options:0 error:nil] : nil;
    NSData* binary = [NSData dataWithContentsOfURL:binaryURL options:NSDataReadingMappedIfSafe error:nil];
    if (![metadata isKindOfClass:NSDictionary.class] || binary == nil || !IsArm64Dylib(binary)) return nil;
    if (![metadata[@"qt_version"] isEqual:version] ||
        !FeatureArraysEqual(metadata[@"disabled_features"], disabled)) return nil;
    NSString* expectedHash = metadata[@"sha256"];
    NSNumber* expectedSize = metadata[@"size"];
    if (![expectedHash isKindOfClass:NSString.class] || expectedHash.length != 64 ||
        ![expectedSize isKindOfClass:NSNumber.class] || expectedSize.unsignedLongLongValue != binary.length)
        return nil;
    return [[SHA256Hex(binary) lowercaseString] isEqualToString:expectedHash.lowercaseString]
        ? binary : nil;
}

static BOOL StoreCachedArtifact(NSData* binary, NSDictionary* metadata, NSError** error) {
    NSString* version = metadata[@"qt_version"];
    NSArray* disabled = NormalizeFeatures(metadata[@"disabled_features"]);
    NSURL* directory = CacheDirectory(version, disabled);
    NSFileManager* fileManager = NSFileManager.defaultManager;
    if (![fileManager createDirectoryAtURL:directory withIntermediateDirectories:YES attributes:nil error:error])
        return NO;
    NSURL* binaryURL = [directory URLByAppendingPathComponent:@"libqmosaic.dylib"];
    NSURL* metadataURL = [directory URLByAppendingPathComponent:@"metadata.json"];
    NSData* metadataData = [NSJSONSerialization dataWithJSONObject:metadata options:NSJSONWritingSortedKeys error:error];
    if (metadataData == nil) return NO;
    if (![binary writeToURL:binaryURL options:NSDataWritingAtomic error:error]) return NO;
    if (![metadataData writeToURL:metadataURL options:NSDataWritingAtomic error:error]) {
        [fileManager removeItemAtURL:binaryURL error:nil];
        return NO;
    }
    return YES;
}

static NSDictionary* MatchingArtifact(NSDictionary* catalog, NSString* version,
                                      NSArray<NSString*>* disabled) {
    if (![catalog isKindOfClass:NSDictionary.class]) return nil;
    NSArray* artifacts = catalog[@"artifacts"];
    if (![artifacts isKindOfClass:NSArray.class]) return nil;
    for (id candidate in artifacts) {
        if (![candidate isKindOfClass:NSDictionary.class]) continue;
        NSDictionary* artifact = candidate;
        if (![artifact[@"qt_version"] isEqual:version]) continue;
        if (!FeatureArraysEqual(artifact[@"disabled_features"], disabled)) continue;
        NSString* architecture = artifact[@"architecture"];
        if (architecture != nil && ![architecture isEqual:@"arm64"]) continue;
        return artifact;
    }
    return nil;
}

static NSURL* EmbeddedRoot(void) {
    NSURL* resources = NSBundle.mainBundle.resourceURL;
    if (resources == nil) return nil;
    NSURL* direct = [resources URLByAppendingPathComponent:@"MosaicQtQPA" isDirectory:YES];
    if ([NSFileManager.defaultManager fileExistsAtPath:direct.path]) return direct;
    NSURL* nested = [[resources URLByAppendingPathComponent:@"Resources" isDirectory:YES]
                     URLByAppendingPathComponent:@"MosaicQtQPA" isDirectory:YES];
    return [NSFileManager.defaultManager fileExistsAtPath:nested.path] ? nested : nil;
}

static NSData* EmbeddedArtifact(NSString* version, NSArray<NSString*>* disabled,
                                NSDictionary** metadata) {
    NSURL* root = EmbeddedRoot();
    if (root == nil) return nil;
    NSData* manifestData = [NSData dataWithContentsOfURL:
        [root URLByAppendingPathComponent:@"manifest.json"]];
    NSDictionary* manifest = manifestData != nil
        ? [NSJSONSerialization JSONObjectWithData:manifestData options:0 error:nil] : nil;
    if (![manifest[@"schema"] isEqual:@2] ||
        ![manifest[@"policy"] isEqual:@"exact-version-feature-fingerprint"]) return nil;
    NSDictionary* artifact = MatchingArtifact(manifest, version, disabled);
    NSString* relative = artifact[@"path"];
    if (![relative isKindOfClass:NSString.class] || relative.length == 0 ||
        [relative containsString:@".."] || [relative hasPrefix:@"/"]) return nil;
    NSString* prefix = @"MosaicQtQPA/";
    if ([relative hasPrefix:prefix]) relative = [relative substringFromIndex:prefix.length];
    NSData* binary = [NSData dataWithContentsOfURL:[root URLByAppendingPathComponent:relative]
                                           options:NSDataReadingMappedIfSafe error:nil];
    if (binary == nil || !IsArm64Dylib(binary)) return nil;
    NSString* expectedHash = artifact[@"sha256"];
    if (![expectedHash isKindOfClass:NSString.class] ||
        ![[SHA256Hex(binary) lowercaseString] isEqualToString:expectedHash.lowercaseString]) return nil;
    if (metadata != nullptr) *metadata = artifact;
    return binary;
}

static NSData* RemoteArtifact(NSString* version, NSArray<NSString*>* disabled,
                              NSDictionary** metadata, NSError** error) {
    NSString* configured = NSProcessInfo.processInfo.environment[@"MOSAIC_QT_QPA_CATALOG_URL"];
    NSURL* catalogURL = [NSURL URLWithString:configured.length > 0 ? configured : kDefaultCatalog];
    NSData* catalogData = FetchData(catalogURL, kMaximumCatalogBytes, error);
    if (catalogData == nil) return nil;
    NSDictionary* catalog = [NSJSONSerialization JSONObjectWithData:catalogData options:0 error:error];
    if (![catalog isKindOfClass:NSDictionary.class] || ![catalog[@"schema"] isEqual:@1] ||
        ![catalog[@"policy"] isEqual:@"exact-version-feature-fingerprint"]) {
        if (error != nullptr) *error = ResolverError(20, @"Qt QPA catalog schema or policy is invalid.");
        return nil;
    }
    NSDictionary* artifact = MatchingArtifact(catalog, version, disabled);
    if (artifact == nil) {
        if (error != nullptr) *error = ResolverError(21, [NSString stringWithFormat:
            @"No Qt QPA artifact matches Qt %@ (%@).", version, ProfileName(disabled)]);
        return nil;
    }
    NSURL* artifactURL = [NSURL URLWithString:artifact[@"url"]];
    NSNumber* expectedSize = artifact[@"size"];
    NSString* expectedHash = artifact[@"sha256"];
    if (!HTTPSURL(artifactURL) || ![expectedSize isKindOfClass:NSNumber.class] ||
        expectedSize.unsignedLongLongValue == 0 || expectedSize.unsignedLongLongValue > kMaximumArtifactBytes ||
        ![expectedHash isKindOfClass:NSString.class] || expectedHash.length != 64) {
        if (error != nullptr) *error = ResolverError(22, @"Qt QPA artifact metadata is invalid.");
        return nil;
    }
    NSData* binary = FetchData(artifactURL, kMaximumArtifactBytes, error);
    if (binary == nil) return nil;
    if (binary.length != expectedSize.unsignedLongLongValue || !IsArm64Dylib(binary) ||
        ![[SHA256Hex(binary) lowercaseString] isEqualToString:expectedHash.lowercaseString]) {
        if (error != nullptr) *error = ResolverError(23, @"Downloaded Qt QPA failed size, Mach-O or SHA-256 validation.");
        return nil;
    }
    if (metadata != nullptr) *metadata = artifact;
    return binary;
}

}  // namespace

NSData* MOSAICResolveQtQPA(NSString* qtVersion,
                           NSArray<NSString*>* disabledFeatures,
                           NSString** diagnostic,
                           NSError** error) {
    if (!IsSafeVersion(qtVersion)) {
        if (error != nullptr) *error = ResolverError(1, @"Invalid guest Qt version.");
        return nil;
    }
    NSArray<NSString*>* disabled = NormalizeFeatures(disabledFeatures);
    NSString* profile = ProfileName(disabled);

    const char* forceRemoteValue = std::getenv("MOSAIC_QT_QPA_FORCE_REMOTE");
    const BOOL forceRemote = forceRemoteValue != nullptr &&
        (std::strcmp(forceRemoteValue, "1") == 0 || strcasecmp(forceRemoteValue, "true") == 0);

    // A newer Mosaic bundle must supersede an older persistent cache. This is
    // important for QPA bug fixes that do not change the guest Qt version or
    // feature fingerprint. Refresh the cache from the exact embedded artifact
    // before considering a previously cached copy.
    if (!forceRemote) {
        NSDictionary* embeddedMetadata = nil;
        NSData* embedded = EmbeddedArtifact(qtVersion, disabled, &embeddedMetadata);
        if (embedded != nil) {
            NSDictionary* cacheMetadata = @{
                @"qt_version": qtVersion,
                @"profile": profile,
                @"disabled_features": disabled,
                @"sha256": SHA256Hex(embedded),
                @"size": @(embedded.length),
                @"source": @"embedded"
            };
            (void)StoreCachedArtifact(embedded, cacheMetadata, nil);
            if (diagnostic != nullptr) *diagnostic = [NSString stringWithFormat:
                @"Qt %@ profile %@ -> exact embedded QPA", qtVersion, profile];
            return embedded;
        }

        NSData* cached = ValidCachedArtifact(qtVersion, disabled);
        if (cached != nil) {
            if (diagnostic != nullptr) *diagnostic = [NSString stringWithFormat:
                @"Qt %@ profile %@ -> persistent QPA cache", qtVersion, profile];
            return cached;
        }
    }

    NSDictionary* remoteMetadata = nil;
    NSError* remoteError = nil;
    NSData* remote = RemoteArtifact(qtVersion, disabled, &remoteMetadata, &remoteError);
    if (remote == nil) {
        if (error != nullptr) *error = remoteError ?: ResolverError(24, @"Qt QPA could not be resolved.");
        return nil;
    }
    NSDictionary* cacheMetadata = @{
        @"qt_version": qtVersion,
        @"profile": profile,
        @"disabled_features": disabled,
        @"sha256": SHA256Hex(remote),
        @"size": @(remote.length),
        @"source": remoteMetadata[@"url"] ?: @"remote"
    };
    NSError* cacheError = nil;
    if (!StoreCachedArtifact(remote, cacheMetadata, &cacheError)) {
        if (error != nullptr) *error = cacheError ?: ResolverError(25, @"Unable to persist Qt QPA cache.");
        return nil;
    }
    if (diagnostic != nullptr) *diagnostic = [NSString stringWithFormat:
        @"Qt %@ profile %@ -> downloaded and verified QPA", qtVersion, profile];
    return remote;
}
