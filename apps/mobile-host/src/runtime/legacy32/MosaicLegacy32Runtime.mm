/*
 * Mosaic — Legacy32 mobile-host integration.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicLegacy32Runtime.h"

#import <CommonCrypto/CommonDigest.h>

#import "MosaicCertificate.h"
#import "MosaicSigner.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/legacy32/AOT32ArtifactCache.h>
#include <mosaic/legacy32/AOT32Carrier.h>
#include <mosaic/legacy32/AOT32Compiler.h>
#include <mosaic/legacy32/AOT32ExecutionABI.h>
#include <mosaic/loader/MachO32Inspector.h>
#include <mosaic/loader/MachO32LegacyProfile.h>
#include <mosaic/process/ApplicationBundle.h>

namespace {

constexpr uint32_t kLegacy32CompilerVersion = 1U;
static NSString* const kLegacy32Profile = @"ios-10.3.4-armv7";
static NSString* const kSyntheticGuestRoot = @"/Applications/Guest.app";
static NSString* const kCarrierName = @"guest-aot32.dylib";
static NSString* const kCarrierStampName = @"guest-aot32.identity";

void SetError(NSError** error, NSInteger code, const mosaic::core::Status& status) {
    if (error == nullptr) return;
    NSString* message = status.message.empty()
        ? @"Il bundle non soddisfa il profilo Legacy32."
        : [NSString stringWithUTF8String:status.message.c_str()];
    *error = [NSError errorWithDomain:@"dev.mosaic.legacy32" code:code userInfo:@{
        NSLocalizedDescriptionKey : message ?: @"Errore Legacy32 sconosciuto."
    }];
}

void SetNSError(NSError** error, NSInteger code, NSString* message) {
    if (error == nullptr) return;
    *error = [NSError errorWithDomain:@"dev.mosaic.legacy32" code:code userInfo:@{
        NSLocalizedDescriptionKey : message ?: @"Errore Legacy32 sconosciuto."
    }];
}

NSString* ArchitectureLabel(mosaic::loader::Architecture architecture) {
    switch (architecture) {
        case mosaic::loader::Architecture::Armv7: return @"armv7";
        case mosaic::loader::Architecture::Armv7s: return @"armv7s";
        default: return nil;
    }
}

BOOL InspectLegacyBundle(NSString* bundlePath,
                         mosaic::process::ApplicationInfo& application,
                         mosaic::loader::ImageInfo& image,
                         NSError** error) {
    if (bundlePath.length == 0) {
        SetNSError(error, 1, @"Percorso bundle Legacy32 vuoto.");
        return NO;
    }

    auto status = mosaic::process::ApplicationBundle().inspect(
        std::string(bundlePath.fileSystemRepresentation), application);
    if (!status) {
        SetError(error, 2, status);
        return NO;
    }
    if (!application.isNativeMobileApplication() || application.executablePath.empty()) {
        SetNSError(error, 3,
                   @"Legacy32 accetta soltanto bundle iOS/iPadOS con layout mobile.");
        return NO;
    }

    status = mosaic::loader::MachO32Inspector().inspectImage(application.executablePath, image);
    if (!status || !mosaic::loader::is32BitArchitecture(image.architecture)) {
        if (!status) SetError(error, 4, status);
        return NO;
    }
    status = mosaic::loader::MachO32LegacyProfile::validate(application.executablePath, image);
    if (!status) {
        SetError(error, 5, status);
        return NO;
    }
    return YES;
}

void HashBytes(CC_SHA256_CTX& context, const void* bytes, size_t size) {
    const auto* cursor = static_cast<const uint8_t*>(bytes);
    while (size > 0U) {
        const size_t amount = std::min<size_t>(size, UINT32_MAX);
        CC_SHA256_Update(&context, cursor, static_cast<CC_LONG>(amount));
        cursor += amount;
        size -= amount;
    }
}

void HashU64(CC_SHA256_CTX& context, uint64_t value) {
    uint8_t bytes[8];
    for (unsigned index = 0U; index < 8U; ++index) {
        bytes[index] = static_cast<uint8_t>(value >> (index * 8U));
    }
    HashBytes(context, bytes, sizeof(bytes));
}

BOOL BundleFingerprint(NSString* bundlePath, NSString** digest, NSError** error) {
    if (digest != nullptr) *digest = nil;
    NSFileManager* manager = NSFileManager.defaultManager;
    NSURL* root = [NSURL fileURLWithPath:bundlePath isDirectory:YES];
    NSArray<NSURLResourceKey>* keys = @[NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey];
    NSDirectoryEnumerator<NSURL*>* enumerator = [manager
        enumeratorAtURL:root includingPropertiesForKeys:keys
        options:0
        errorHandler:^BOOL(NSURL*, NSError* inner) {
            if (error != nullptr && *error == nil) *error = inner;
            return NO;
        }];

    NSMutableArray<NSString*>* paths = [NSMutableArray array];
    for (NSURL* url in enumerator) {
        NSString* relative = [url.path substringFromIndex:
            MIN(url.path.length, bundlePath.length + 1U)];
        if ([relative hasPrefix:@".MosaicRuntime/"] ||
            [relative isEqualToString:@".MosaicRuntime"]) {
            [enumerator skipDescendants];
            continue;
        }
        NSNumber* regular = nil;
        NSNumber* symbolic = nil;
        [url getResourceValue:&regular forKey:NSURLIsRegularFileKey error:nil];
        [url getResourceValue:&symbolic forKey:NSURLIsSymbolicLinkKey error:nil];
        if (regular.boolValue && !symbolic.boolValue) [paths addObject:relative];
    }
    if (error != nullptr && *error != nil) return NO;
    [paths sortUsingSelector:@selector(compare:)];

    CC_SHA256_CTX context;
    CC_SHA256_Init(&context);
    static constexpr char domain[] = "Mosaic.Legacy32.SourceSet.v1";
    HashBytes(context, domain, sizeof(domain) - 1U);

    for (NSString* relative in paths) {
        NSData* pathBytes = [relative dataUsingEncoding:NSUTF8StringEncoding];
        HashU64(context, pathBytes.length);
        HashBytes(context, pathBytes.bytes, pathBytes.length);

        NSString* fullPath = [bundlePath stringByAppendingPathComponent:relative];
        NSDictionary* attributes = [manager attributesOfItemAtPath:fullPath error:error];
        if (attributes == nil) return NO;
        const uint64_t expectedSize = [attributes[NSFileSize] unsignedLongLongValue];
        HashU64(context, expectedSize);

        NSFileHandle* handle = [NSFileHandle fileHandleForReadingAtPath:fullPath];
        if (handle == nil) {
            SetNSError(error, 6, [NSString stringWithFormat:
                @"Impossibile leggere %@ per il fingerprint Legacy32.", relative]);
            return NO;
        }
        uint64_t readBytes = 0U;
        @try {
            while (true) {
                NSData* chunk = [handle readDataOfLength:1024U * 1024U];
                if (chunk.length == 0U) break;
                HashBytes(context, chunk.bytes, chunk.length);
                readBytes += chunk.length;
            }
        } @catch (NSException* exception) {
            [handle closeFile];
            SetNSError(error, 7, [NSString stringWithFormat:
                @"Lettura di %@ fallita durante il fingerprint: %@",
                relative, exception.reason ?: @"eccezione sconosciuta"]);
            return NO;
        }
        [handle closeFile];
        if (readBytes != expectedSize) {
            SetNSError(error, 8, @"Un file del bundle è cambiato durante il fingerprint Legacy32.");
            return NO;
        }
    }

    unsigned char bytes[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_Final(bytes, &context);
    NSMutableString* value = [NSMutableString stringWithCapacity:CC_SHA256_DIGEST_LENGTH * 2U];
    for (unsigned index = 0U; index < CC_SHA256_DIGEST_LENGTH; ++index) {
        [value appendFormat:@"%02x", bytes[index]];
    }
    if (digest != nullptr) *digest = value;
    return YES;
}

BOOL GuestPathAndLocator(NSString* bundlePath,
                         const mosaic::process::ApplicationInfo& application,
                         std::string& mainGuestPath,
                         mosaic::legacy32::Dyld32ImageLocator& locator,
                         NSError** error) {
    std::error_code ec;
    std::filesystem::path relative = std::filesystem::relative(
        std::filesystem::path(application.executablePath),
        std::filesystem::path(application.bundlePath), ec);
    if (ec || relative.empty() || relative.is_absolute()) {
        SetNSError(error, 9, @"L'eseguibile Legacy32 non risolve nel bundle applicazione.");
        return NO;
    }
    for (const auto& part : relative) {
        if (part == "..") {
            SetNSError(error, 9, @"L'eseguibile Legacy32 risolve fuori dal bundle applicazione.");
            return NO;
        }
    }

    const std::string guestRoot(kSyntheticGuestRoot.fileSystemRepresentation);
    mainGuestPath = guestRoot + "/" + relative.generic_string();
    const std::string hostRoot(bundlePath.fileSystemRepresentation);

    locator = [guestRoot, hostRoot](std::string_view guestPath,
                                    std::string& sourcePath) -> mosaic::core::Status {
        if (guestPath.size() < guestRoot.size() ||
            guestPath.substr(0U, guestRoot.size()) != guestRoot ||
            (guestPath.size() > guestRoot.size() && guestPath[guestRoot.size()] != '/')) {
            return mosaic::core::Status::error(
                mosaic::core::StatusCode::NotFound,
                "Legacy32 dependency is not embedded in the application bundle");
        }
        std::string relativePath(guestPath.substr(guestRoot.size()));
        while (!relativePath.empty() && relativePath.front() == '/') {
            relativePath.erase(relativePath.begin());
        }
        std::filesystem::path relativeFS(relativePath);
        if (relativeFS.is_absolute()) {
            return mosaic::core::Status::error(
                mosaic::core::StatusCode::InvalidFormat,
                "Legacy32 dependency path escaped the guest bundle root");
        }
        for (const auto& part : relativeFS) {
            if (part == "..") {
                return mosaic::core::Status::error(
                    mosaic::core::StatusCode::InvalidFormat,
                    "Legacy32 dependency path contains parent traversal");
            }
        }
        const std::filesystem::path candidate =
            std::filesystem::path(hostRoot) / relativeFS;
        std::error_code existsError;
        const bool exists = std::filesystem::is_regular_file(candidate, existsError);
        if (existsError || !exists) {
            return mosaic::core::Status::error(
                mosaic::core::StatusCode::NotFound,
                "Legacy32 embedded dependency is not staged in the bundle");
        }
        sourcePath = candidate.string();
        return mosaic::core::Status::ok();
    };
    return YES;
}

NSString* CarrierStamp(NSString* runnerExtensionIdentifier) {
    NSString* certificate = MOSAICCertificateDescription() ?: @"<unknown-certificate>";
    return [NSString stringWithFormat:@"v1|%@|%@",
        runnerExtensionIdentifier ?: @"", certificate];
}

BOOL EnsureSignedCarrier(const mosaic::legacy32::AOT32Artifact& artifact,
                         NSURL* cacheRoot,
                         NSString* runnerExtensionIdentifier,
                         NSURL** carrierURL,
                         NSError** error) {
    if (carrierURL != nullptr) *carrierURL = nil;
    if (runnerExtensionIdentifier.length == 0) {
        SetNSError(error, 14, @"Identità della runner Legacy32 mancante.");
        return NO;
    }

    NSURL* output = [cacheRoot URLByAppendingPathComponent:kCarrierName];
    NSURL* stampURL = [cacheRoot URLByAppendingPathComponent:kCarrierStampName];
    NSString* expectedStamp = CarrierStamp(runnerExtensionIdentifier);
    NSString* existingStamp = [NSString stringWithContentsOfURL:stampURL
        encoding:NSUTF8StringEncoding error:nil];
    if ([existingStamp isEqualToString:expectedStamp] &&
        [NSFileManager.defaultManager fileExistsAtPath:output.path]) {
        if (carrierURL != nullptr) *carrierURL = output;
        return YES;
    }

    std::vector<uint8_t> carrierBytes;
    mosaic::legacy32::AOT32CarrierLayout layout;
    auto status = mosaic::legacy32::AOT32Carrier::build(
        std::span<const uint8_t>(artifact.code), carrierBytes, &layout);
    if (!status) {
        SetError(error, 15, status);
        return NO;
    }
    if (layout.codeSize != artifact.code.size()) {
        SetNSError(error, 15, @"Il carrier AOT32 non contiene l'intero payload tradotto.");
        return NO;
    }

    NSData* unsignedCarrier = [NSData dataWithBytes:carrierBytes.data()
                                             length:carrierBytes.size()];
    NSError* signingError = nil;
    MOSAICSigningIdentity* identity = MOSAICLoadIdentityForGuests(&signingError);
    if (identity == nil) {
        if (error != nullptr) *error = signingError;
        return NO;
    }
    NSData* signedCarrier = MOSAICSignGuestMachO(
        unsignedCarrier, identity, runnerExtensionIdentifier, &signingError);
    if (signedCarrier == nil) {
        if (error != nullptr) *error = signingError;
        return NO;
    }

    if (![signedCarrier writeToURL:output options:NSDataWritingAtomic error:error]) return NO;
    if (![expectedStamp writeToURL:stampURL atomically:YES
                          encoding:NSUTF8StringEncoding error:error]) {
        [NSFileManager.defaultManager removeItemAtURL:output error:nil];
        return NO;
    }
    if (carrierURL != nullptr) *carrierURL = output;
    return YES;
}

}  // namespace

@implementation MOSAICLegacy32PreparedArtifact
@end

BOOL MOSAICBundleUsesLegacyARM32(NSString* bundlePath,
                                 NSString* _Nullable * _Nullable architecture,
                                 NSError** error) {
    if (architecture != nullptr) *architecture = nil;
    mosaic::process::ApplicationInfo application;
    mosaic::loader::ImageInfo image;
    if (!InspectLegacyBundle(bundlePath, application, image, error)) return NO;

    NSString* label = ArchitectureLabel(image.architecture);
    if (label.length == 0) return NO;
    if (architecture != nullptr) *architecture = label;
    return YES;
}

MOSAICLegacy32PreparedArtifact* MOSAICPrepareLegacy32Artifact(
    NSString* bundlePath,
    NSString* appGroupIdentifier,
    NSString* runnerExtensionIdentifier,
    void (^outputHandler)(NSString* line),
    NSError** error) {
    mosaic::process::ApplicationInfo application;
    mosaic::loader::ImageInfo mainImage;
    if (!InspectLegacyBundle(bundlePath, application, mainImage, error)) return nil;

    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:appGroupIdentifier];
    if (groupURL == nil) {
        SetNSError(error, 10, @"Il contenitore della runner slot Legacy32 non è accessibile.");
        return nil;
    }

    std::string mainGuestPath;
    mosaic::legacy32::Dyld32ImageLocator locator;
    if (!GuestPathAndLocator(bundlePath, application, mainGuestPath, locator, error)) return nil;

    NSString* digest = nil;
    if (!BundleFingerprint(bundlePath, &digest, error)) return nil;

    mosaic::legacy32::AOT32CacheIdentity identity;
    identity.sourceSHA256 = std::string(digest.UTF8String);
    identity.sliceOffset = mainImage.sliceOffset;
    identity.sliceSize = mainImage.sliceSize;
    identity.compilerVersion = kLegacy32CompilerVersion;
    identity.executionABIVersion = mosaic::legacy32::AOT32ExecutionABI::kVersion;
    identity.compatibilityProfile = std::string(kLegacy32Profile.UTF8String);

    std::string key;
    auto status = mosaic::legacy32::AOT32ArtifactCache::key(identity, key);
    if (!status) {
        SetError(error, 11, status);
        return nil;
    }

    NSURL* cacheRoot = [[groupURL URLByAppendingPathComponent:@"MosaicRunner/legacy32" isDirectory:YES]
        URLByAppendingPathComponent:[NSString stringWithUTF8String:key.c_str()] isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:cacheRoot
        withIntermediateDirectories:YES attributes:nil error:error]) return nil;
    NSURL* artifactURL = [cacheRoot URLByAppendingPathComponent:@"guest.mo32"];

    mosaic::legacy32::AOT32Artifact artifact;
    mosaic::legacy32::AOT32ArtifactManifest manifest;
    status = mosaic::legacy32::AOT32ArtifactCache::loadValidated(
        std::string(artifactURL.path.fileSystemRepresentation), identity,
        artifact, &manifest);
    const BOOL cacheHit = !!status;

    mosaic::legacy32::AOT32CompileReport report;
    if (!cacheHit) {
        if (outputHandler != nil) {
            outputHandler(@"Legacy32: compilazione AOT ARMv7/Thumb → AArch64 in preparazione…");
        }

        mosaic::legacy32::AOT32CompileConfig compileConfig;
        compileConfig.graph.maximumBlocks = 262'144U;
        compileConfig.graph.maximumInstructionsPerBlock = 2'048U;
        compileConfig.graph.maximumBytesPerBlock = 64U * 1024U;

        mosaic::legacy32::Dyld32ImageSetConfig imageSetConfig;
        status = mosaic::legacy32::AOT32Compiler::compileImageSet(
            application.executablePath, mainGuestPath, locator,
            imageSetConfig, compileConfig, artifact, &report);
        if (!status) {
            SetError(error, 12, status);
            return nil;
        }

        manifest.identity = identity;
        manifest.blockCount = artifact.blocks.size();
        manifest.codeSize = artifact.code.size();
        manifest.seedCount = report.totalStaticSeedCount;
        manifest.unsupportedInstructionCount = 0U;
        status = mosaic::legacy32::AOT32ArtifactCache::storeAtomic(
            std::string(artifactURL.path.fileSystemRepresentation), artifact, manifest);
        if (!status) {
            SetError(error, 13, status);
            return nil;
        }
    } else if (outputHandler != nil) {
        outputHandler([NSString stringWithFormat:
            @"Legacy32 AOT cache hit: %llu blocchi, %llu byte host code.",
            (unsigned long long)manifest.blockCount,
            (unsigned long long)manifest.codeSize]);
    }

    NSURL* carrierURL = nil;
    if (!EnsureSignedCarrier(artifact, cacheRoot, runnerExtensionIdentifier,
                             &carrierURL, error)) {
        return nil;
    }

    if (!cacheHit && outputHandler != nil) {
        outputHandler([NSString stringWithFormat:
            @"Legacy32 AOT pronto: %lu immagini, %lu blocchi, %lu seed statici, %llu bind dyld; carrier ARM64 firmato.",
            (unsigned long)report.loadedImageCount,
            (unsigned long)report.compiledBlockCount,
            (unsigned long)report.totalStaticSeedCount,
            (unsigned long long)report.dyldBindOperationCount]);
    }

    MOSAICLegacy32PreparedArtifact* prepared = [[MOSAICLegacy32PreparedArtifact alloc] init];
    prepared.artifactURL = artifactURL;
    prepared.carrierURL = carrierURL;
    prepared.cacheKey = [NSString stringWithUTF8String:key.c_str()];
    prepared.architecture = ArchitectureLabel(mainImage.architecture);
    prepared.mainGuestPath = [NSString stringWithUTF8String:mainGuestPath.c_str()];
    prepared.imageCount = cacheHit ? 0U : report.loadedImageCount;
    prepared.blockCount = static_cast<NSUInteger>(manifest.blockCount);
    prepared.staticSeedCount = static_cast<NSUInteger>(manifest.seedCount);
    prepared.dyldBindCount = cacheHit ? 0U : report.dyldBindOperationCount;
    prepared.cacheHit = cacheHit;
    return prepared;
}

NSString* MOSAICLegacy32ProviderName(void) {
    return @"Legacy iOS ARM32 (AOT)";
}
