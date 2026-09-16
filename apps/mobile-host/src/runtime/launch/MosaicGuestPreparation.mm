/*
 * Mosaic — guest preparation pipeline.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: main executable extraction/signing, dependency patching, exact-minor
 * Qt QPA substitution, MSys refresh from the host build, and generation-bound
 * runner bundle caching.
 */
#import "MosaicLaunchInternal.h"

#import <CoreFoundation/CFByteOrder.h>
#import <mach-o/fat.h>
#import <mach-o/loader.h>
#import <mach/machine.h>

#import "MosaicCertificate.h"
#import "MosaicMachO.h"
#include "MosaicMachOInspection.h"
#import "MosaicQtQPAStaging.h"
#import "MosaicSigner.h"
#import "MosaicLocalization.h"

#include <cstring>
#include <filesystem>
#include <string>

#include <mosaic/process/ApplicationBundle.h>

NSString* const MOSAICGuestKindMacOS = @"macos";
NSString* const MOSAICGuestKindUIKit = @"uikit";

namespace {

static NSString* const kAOTRelativePath = @"Contents/Resources/Mosaic/main.aot";
static NSString* const kMacDylibRelativePath = @"Contents/Resources/Mosaic/main.dylib";
static NSString* const kMobileRuntimeDirectory = @".MosaicRuntime";
// Version 22 preserves guest @executable_path semantics after MH_EXECUTE ->
// MH_DYLIB conversion by rewriting converted-image anchors to @loader_path.
static NSString* const kDylibCacheVersion = @"22";
// Version 50 preserves the guest executable anchor throughout the closure,
// including dylibs/frameworks located outside Contents/MacOS.
static NSString* const kGuestBundleCacheVersion = @"50";
static const uint32_t kMHNoDynamicAccess = 0x00000400;

struct GuestBundleLayout {
    NSString* executablePath = nil;
    NSString* executableRelativePath = nil;
    NSString* infoPlistPath = nil;
    NSDictionary* info = nil;
    BOOL nativeUIKit = NO;
};

static BOOL InspectGuestBundle(NSString* bundlePath,
                               GuestBundleLayout& layout,
                               NSError** error) {
    if (bundlePath.length == 0) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:30 userInfo:@{
                NSLocalizedDescriptionKey : @"Percorso bundle guest vuoto."
            }];
        }
        return NO;
    }

    mosaic::process::ApplicationInfo application;
    const auto status = mosaic::process::ApplicationBundle().inspect(
        std::string(bundlePath.fileSystemRepresentation), application);
    if (!status) {
        if (error != nullptr) {
            NSString* reason = [NSString stringWithUTF8String:status.message.c_str()];
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:30 userInfo:@{
                NSLocalizedDescriptionKey : reason.length > 0
                    ? reason : @"Bundle Apple guest non valido."
            }];
        }
        return NO;
    }

    std::error_code relativeError;
    std::filesystem::path relative = std::filesystem::relative(
        std::filesystem::path(application.executablePath),
        std::filesystem::path(application.bundlePath), relativeError);
    if (relativeError || relative.empty() || relative.is_absolute()) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:31 userInfo:@{
                NSLocalizedDescriptionKey : @"L'eseguibile guest non risolve nel bundle."
            }];
        }
        return NO;
    }
    for (const auto& component : relative) {
        if (component == "..") {
            if (error != nullptr) {
                *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:31 userInfo:@{
                    NSLocalizedDescriptionKey : @"L'eseguibile guest risolve fuori dal bundle."
                }];
            }
            return NO;
        }
    }

    layout.executablePath = [NSString stringWithUTF8String:application.executablePath.c_str()];
    layout.executableRelativePath = [NSString stringWithUTF8String:relative.generic_string().c_str()];
    layout.infoPlistPath = [NSString stringWithUTF8String:application.infoPlistPath.c_str()];
    layout.info = [NSDictionary dictionaryWithContentsOfFile:layout.infoPlistPath] ?: @{};
    NSString* rootInfo = [[bundlePath stringByAppendingPathComponent:@"Info.plist"]
        stringByStandardizingPath];
    layout.nativeUIKit = [[layout.infoPlistPath stringByStandardizingPath] isEqualToString:rootInfo];
    return layout.executablePath.length > 0 && layout.executableRelativePath.length > 0;
}

static NSString* GuestExecutablePath(NSString* bundlePath) {
    GuestBundleLayout layout;
    return InspectGuestBundle(bundlePath, layout, nil) ? layout.executablePath : nil;
}

static BOOL GuestUsesNativeUIKit(NSString* bundlePath) {
    GuestBundleLayout layout;
    return InspectGuestBundle(bundlePath, layout, nil) && layout.nativeUIKit;
}

static NSString* GuestExecutableRelativePath(NSString* bundlePath) {
    GuestBundleLayout layout;
    return InspectGuestBundle(bundlePath, layout, nil) ? layout.executableRelativePath : nil;
}

static NSDictionary* GuestInfoDictionary(NSString* bundlePath) {
    GuestBundleLayout layout;
    return InspectGuestBundle(bundlePath, layout, nil) ? layout.info : @{};
}

static std::span<const uint8_t> GuestDataBytes(NSData* data) {
    return std::span<const uint8_t>(static_cast<const uint8_t*>(data.bytes),
                                    static_cast<size_t>(data.length));
}

static NSData* ARM64MachOSlice(NSData* file) {
    if (file == nil) return nil;
    const auto slice = mosaic::mobile::macho_inspection::arm64Slice(GuestDataBytes(file));
    if (!slice.has_value()) return nil;
    if (slice->offset == 0 && slice->size == static_cast<size_t>(file.length)) return file;
    return [file subdataWithRange:NSMakeRange(static_cast<NSUInteger>(slice->offset),
                                               static_cast<NSUInteger>(slice->size))];
}

static NSData* GuestExecutableSlice(NSString* bundlePath, NSError** error) {
    NSString* executablePath = GuestExecutablePath(bundlePath);
    NSData* file = executablePath != nil
        ? [NSData dataWithContentsOfFile:executablePath options:NSDataReadingMappedIfSafe error:error]
        : nil;
    NSData* slice = ARM64MachOSlice(file);
    if (slice != nil) return slice;
    if (error != nullptr && *error == nil) {
        *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:6 userInfo:@{
            NSLocalizedDescriptionKey : file.length < sizeof(uint32_t)
                ? MOSAICL(@"runtime.preparation.guest_executable_is_missing_or_truncated")
                : MOSAICL(@"runtime.preparation.the_bundle_does_not_contain_an_arm64_slice")
        }];
    }
    return nil;
}

static BOOL CachedDylibUsable(NSString* dylibPath,
                              NSString* versionPath,
                              NSString* expectedVersion) {
    NSString* cachedVersion = [NSString stringWithContentsOfFile:versionPath
                                                        encoding:NSUTF8StringEncoding error:nil];
    if (![cachedVersion isEqualToString:expectedVersion]) return NO;
    NSData* data = [NSData dataWithContentsOfFile:dylibPath options:NSDataReadingMappedIfSafe error:nil];
    if (data == nil) return NO;
    const auto bytes = GuestDataBytes(data);
    const auto table = mosaic::mobile::macho_inspection::commandTable(bytes);
    if (!table.has_value() || table->header.filetype != MH_DYLIB ||
        (table->header.flags & kMHNoDynamicAccess) != 0) return NO;
    return mosaic::mobile::macho_inspection::hasValidDylibIdentifier(bytes);
}

static NSString* SignedDylibPath(NSString* bundlePath, NSString* cacheTag) {
    if (!GuestUsesNativeUIKit(bundlePath)) {
        if (cacheTag.length == 0) {
            return [bundlePath stringByAppendingPathComponent:kMacDylibRelativePath];
        }
        NSString* relative = [NSString stringWithFormat:@"Contents/Resources/Mosaic/main.%@.dylib",
                                                        cacheTag];
        return [bundlePath stringByAppendingPathComponent:relative];
    }

    NSString* fileName = cacheTag.length > 0
        ? [NSString stringWithFormat:@"main.%@.dylib", cacheTag]
        : @"main.dylib";
    return [[bundlePath stringByAppendingPathComponent:kMobileRuntimeDirectory]
        stringByAppendingPathComponent:fileName];
}

#if TARGET_OS_IOS
static NSData* OptionalARM64MachOSlice(NSString* path) {
    NSData* file = [NSData dataWithContentsOfFile:path options:NSDataReadingMappedIfSafe error:nil];
    return ARM64MachOSlice(file);
}

static BOOL NativeUIKitSecondaryBundleRelativePath(NSString* relative) {
    return [relative hasPrefix:@"PlugIns/"] ||
           [relative hasPrefix:@"AppClips/"] ||
           [relative hasPrefix:@"Watch/"];
}

static NSString* SafeCacheComponent(NSString* value) {
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSArray<NSString*>* pieces = [value componentsSeparatedByCharactersInSet:allowed.invertedSet];
    NSString* safe = [pieces componentsJoinedByString:@"_"];
    return safe.length > 0 ? safe : @"guest";
}

static NSString* GuestBundleCacheKey(NSString* bundlePath) {
    NSDictionary* info = GuestInfoDictionary(bundlePath);
    NSString* executablePath = GuestExecutablePath(bundlePath);
    NSDictionary* attributes = [NSFileManager.defaultManager attributesOfItemAtPath:executablePath error:nil] ?: @{};
    const unsigned long long size = [attributes[NSFileSize] unsignedLongLongValue];
    const long long modified = static_cast<long long>([attributes[NSFileModificationDate] timeIntervalSince1970]);
    NSString* guestKind = GuestUsesNativeUIKit(bundlePath) ? MOSAICGuestKindUIKit : MOSAICGuestKindMacOS;
    NSString* raw = [NSString stringWithFormat:@"%@-%@-%@-%@-%llu-%lld-v%@",
        info[@"CFBundleIdentifier"] ?: bundlePath.lastPathComponent,
        info[@"CFBundleShortVersionString"] ?: @"0", info[@"CFBundleVersion"] ?: @"0",
        guestKind, size, modified, kGuestBundleCacheVersion];
    return SafeCacheComponent(raw);
}

static NSString* GuestPreparationCompatibilityMarker(NSString* bundlePath,
                                                        NSString** diagnostic) {
    NSString* qpaDiagnostic = nil;
    NSString* qpaIdentity = MOSAICQtQPACompatibilityIdentityForGuestBundle(
        [NSURL fileURLWithPath:bundlePath isDirectory:YES], &qpaDiagnostic);
    if (qpaIdentity == nil) {
        if (diagnostic != nullptr) *diagnostic = qpaDiagnostic;
        return nil;
    }
    if (diagnostic != nullptr) *diagnostic = qpaDiagnostic;
    return [NSString stringWithFormat:@"%@|%@", kGuestBundleCacheVersion, qpaIdentity];
}

static NSString* GuestBundleCacheFamilyPrefix(NSString* cacheKey) {
    NSRange marker = [cacheKey rangeOfString:@"-v" options:NSBackwardsSearch];
    if (marker.location == NSNotFound || marker.location + 2 >= cacheKey.length) return cacheKey;
    NSString* suffix = [cacheKey substringFromIndex:marker.location + 2];
    NSCharacterSet* nonDigits = NSCharacterSet.decimalDigitCharacterSet.invertedSet;
    if ([suffix rangeOfCharacterFromSet:nonDigits].location != NSNotFound) return cacheKey;
    return [cacheKey substringToIndex:marker.location];
}

static void EvictLeftoverGuestBundleTemps(NSURL* bundlesRoot) {
    if (bundlesRoot == nil) return;
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSArray<NSURL*>* items = [fileManager contentsOfDirectoryAtURL:bundlesRoot
        includingPropertiesForKeys:nil options:0 error:nil];
    for (NSURL* item in items) {
        NSString* name = item.lastPathComponent;
        if ([name hasPrefix:@"."] && [name hasSuffix:@".tmp"])
            [fileManager removeItemAtURL:item error:nil];
    }
}

static void EvictStaleGuestBundleCaches(NSURL* bundlesRoot, NSString* cacheKey) {
    if (bundlesRoot == nil || cacheKey.length == 0) return;
    EvictLeftoverGuestBundleTemps(bundlesRoot);
    NSString* family = GuestBundleCacheFamilyPrefix(cacheKey);
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSArray<NSURL*>* items = [fileManager contentsOfDirectoryAtURL:bundlesRoot
        includingPropertiesForKeys:nil options:NSDirectoryEnumerationSkipsHiddenFiles error:nil];
    for (NSURL* item in items) {
        NSString* name = item.lastPathComponent;
        if ([name isEqualToString:cacheKey]) continue;
        if (family.length > 0 && [name hasPrefix:family] &&
            [name rangeOfString:@"-v"].location != NSNotFound)
            [fileManager removeItemAtURL:item error:nil];
    }
}

static BOOL ReplaceFileAtomically(NSData* data,
                                  NSString* path,
                                  NSNumber* permissions,
                                  NSError** error) {
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSString* temporary = [[path stringByDeletingLastPathComponent]
        stringByAppendingPathComponent:[NSString stringWithFormat:@".%@.%@.tmp",
            path.lastPathComponent, NSUUID.UUID.UUIDString]];
    if (![data writeToFile:temporary options:0 error:error]) return NO;
    if (permissions != nil)
        [fileManager setAttributes:@{NSFilePosixPermissions : permissions} ofItemAtPath:temporary error:nil];
    [fileManager removeItemAtPath:path error:nil];
    if (![fileManager moveItemAtPath:temporary toPath:path error:error]) {
        [fileManager removeItemAtPath:temporary error:nil];
        return NO;
    }
    return YES;
}
#endif

}  // namespace

@implementation MOSAICPreparedGuestBundle
@end

NSString* MOSAICPrepareSignedGuestDylib(NSString* bundlePath,
                                         NSString* signingIdentifier,
                                         NSString* cacheTag,
                                         NSError** error) {
    NSString* aotPath = [bundlePath stringByAppendingPathComponent:kAOTRelativePath];
    NSString* dylibPath = SignedDylibPath(bundlePath, cacheTag);
    NSString* versionPath = [dylibPath stringByAppendingString:@".version"];
    NSString* guestKind = GuestUsesNativeUIKit(bundlePath) ? MOSAICGuestKindUIKit : MOSAICGuestKindMacOS;
    NSString* expectedVersion = [NSString stringWithFormat:@"%@|%@|%@",
                                  kDylibCacheVersion, signingIdentifier ?: @"", guestKind];
    NSFileManager* fileManager = NSFileManager.defaultManager;

    if ([fileManager fileExistsAtPath:dylibPath] &&
        CachedDylibUsable(dylibPath, versionPath, expectedVersion)) {
        NSString* executablePath = GuestExecutablePath(bundlePath);
        NSDictionary* aotAttributes = [fileManager attributesOfItemAtPath:aotPath error:nil];
        NSDictionary* executableAttributes = [fileManager attributesOfItemAtPath:executablePath error:nil];
        NSDictionary* dylibAttributes = [fileManager attributesOfItemAtPath:dylibPath error:nil];
        NSDate* aotDate = aotAttributes[NSFileModificationDate] ?: [NSDate distantPast];
        NSDate* executableDate = executableAttributes[NSFileModificationDate] ?: [NSDate distantPast];
        NSDate* dylibDate = dylibAttributes[NSFileModificationDate] ?: [NSDate distantFuture];
        if ([dylibDate compare:aotDate] != NSOrderedAscending &&
            [dylibDate compare:executableDate] != NSOrderedAscending) return dylibPath;
    }

    NSError* innerError = nil;
    NSData* machO = GuestExecutableSlice(bundlePath, &innerError);
    if (machO == nil) { if (error != nullptr) *error = innerError; return nil; }
    NSData* converted = MOSAICPatchGuestMachO(machO, @"main.dylib", &innerError);
    NSData* patched = converted != nil
        ? MOSAICPatchConvertedGuestExecutablePaths(converted, &innerError) : nil;
    if (patched == nil) { if (error != nullptr) *error = innerError; return nil; }

    MOSAICSigningIdentity* identity = MOSAICLoadIdentityForGuests(&innerError);
    if (identity == nil) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:1 userInfo:@{
                NSLocalizedDescriptionKey : [NSString stringWithFormat:
                    @"Nessun certificato di firma disponibile. %@",
                    innerError.localizedDescription ?: @""]
            }];
        }
        return nil;
    }

    NSData* signedImage = MOSAICSignGuestMachO(patched, identity, signingIdentifier, &innerError);
    if (signedImage == nil) { if (error != nullptr) *error = innerError; return nil; }

    NSString* directory = [dylibPath stringByDeletingLastPathComponent];
    if (![fileManager createDirectoryAtPath:directory
                withIntermediateDirectories:YES attributes:nil error:&innerError]) {
        if (error != nullptr) *error = innerError;
        return nil;
    }
    NSString* temporaryPath = [directory stringByAppendingPathComponent:
        [NSString stringWithFormat:@".%@.%@.tmp", dylibPath.lastPathComponent,
                                   NSUUID.UUID.UUIDString]];
    if (![signedImage writeToFile:temporaryPath atomically:YES]) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:2 userInfo:@{
                NSLocalizedDescriptionKey : MOSAICL(@"runtime.preparation.unable_to_write_the_signed_guest")
            }];
        }
        return nil;
    }
    [fileManager removeItemAtPath:dylibPath error:nil];
    [fileManager removeItemAtPath:versionPath error:nil];
    if (![fileManager moveItemAtPath:temporaryPath toPath:dylibPath error:&innerError]) {
        if (error != nullptr) *error = innerError;
        return nil;
    }
    if (![expectedVersion writeToFile:versionPath atomically:YES
                              encoding:NSUTF8StringEncoding error:&innerError]) {
        [fileManager removeItemAtPath:dylibPath error:nil];
        if (error != nullptr) *error = innerError;
        return nil;
    }
    return dylibPath;
}

#if TARGET_OS_IOS
MOSAICPreparedGuestBundle* MOSAICPrepareSharedGuestBundle(
    NSString* bundlePath,
    NSString* signedMainPath,
    NSString* appGroupIdentifier,
    NSString* runnerExtensionIdentifier,
    void (^outputHandler)(NSString* line),
    NSError** error) {
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSURL* groupURL = [fileManager
        containerURLForSecurityApplicationGroupIdentifier:appGroupIdentifier];
    if (groupURL == nil) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:20 userInfo:@{
                NSLocalizedDescriptionKey : MOSAICL(@"runtime.preparation.the_runner_slot_container_is_not_accessible")
            }];
        }
        return nil;
    }

    GuestBundleLayout layout;
    if (!InspectGuestBundle(bundlePath, layout, error)) return nil;
    const BOOL nativeUIKit = layout.nativeUIKit;
    NSString* guestKind = nativeUIKit ? MOSAICGuestKindUIKit : MOSAICGuestKindMacOS;
    NSString* cacheKey = GuestBundleCacheKey(bundlePath);
    // Slot app-group containers can be recreated when the host/appex bundle is
    // reinstalled during development. Keep the expensive prepared closure in
    // Mosaic's persistent VFS app group instead, namespaced by runner identity
    // because every slot signs guest images with a distinct extension ID.
    NSURL* persistentGroupURL = [fileManager
        containerURLForSecurityApplicationGroupIdentifier:@"group.dev.mosaic.vfs"];
    NSURL* cacheBaseURL = persistentGroupURL != nil
        ? [[[persistentGroupURL URLByAppendingPathComponent:@"MosaicRunner/PreparedBundles" isDirectory:YES]
            URLByAppendingPathComponent:SafeCacheComponent(runnerExtensionIdentifier) isDirectory:YES]
            URLByAppendingPathComponent:@"bundles" isDirectory:YES]
        : [groupURL URLByAppendingPathComponent:@"MosaicRunner/bundles" isDirectory:YES];
    NSURL* cacheRoot = [cacheBaseURL URLByAppendingPathComponent:cacheKey isDirectory:YES];
    NSURL* cachedBundle = [cacheRoot URLByAppendingPathComponent:@"Guest.app" isDirectory:YES];
    NSURL* marker = [cacheRoot URLByAppendingPathComponent:@"ready.version"];
    NSString* compatibilityDiagnostic = nil;
    NSString* expectedReadyVersion = GuestPreparationCompatibilityMarker(
        bundlePath, &compatibilityDiagnostic);
    if (expectedReadyVersion == nil) {
        if (outputHandler != nil) outputHandler([NSString stringWithFormat:
            @"[MosaicQtQPA] ERRORE cache identity: %@",
            compatibilityDiagnostic ?: @"QPA compatibility identity unavailable"]);
        if (error != nullptr) *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:23 userInfo:@{
            NSLocalizedDescriptionKey : compatibilityDiagnostic ?:
                @"Qt QPA compatibility identity could not be established."
        }];
        return nil;
    }
    NSString* readyVersion = [NSString stringWithContentsOfURL:marker encoding:NSUTF8StringEncoding error:nil];
    NSString* executableRelative = layout.executableRelativePath;
    NSString* frameworksRelative = nativeUIKit ? @"Frameworks" : @"Contents/Frameworks";
    NSURL* bundlesRoot = [cacheRoot URLByDeletingLastPathComponent];
    if ([readyVersion isEqualToString:expectedReadyVersion] &&
        [fileManager fileExistsAtPath:[cachedBundle.path stringByAppendingPathComponent:executableRelative]]) {
        EvictStaleGuestBundleCaches(bundlesRoot, cacheKey);
        MOSAICPreparedGuestBundle* prepared = [[MOSAICPreparedGuestBundle alloc] init];
        prepared.bundleURL = cachedBundle;
        prepared.cacheKey = cacheKey;
        prepared.executableRelativePath = executableRelative;
        prepared.guestKind = guestKind;
        prepared.bundleIdentifier = layout.info[@"CFBundleIdentifier"];
        prepared.startupGracePeriod = nativeUIKit ? 1.0 :
            ([fileManager fileExistsAtPath:[cachedBundle.path stringByAppendingPathComponent:frameworksRelative]]
                ? 5.0 : 0.5);
        return prepared;
    }

    if (![fileManager createDirectoryAtURL:bundlesRoot withIntermediateDirectories:YES
                                attributes:nil error:error]) return nil;
    EvictLeftoverGuestBundleTemps(bundlesRoot);
    NSURL* temporaryRoot = [bundlesRoot URLByAppendingPathComponent:
        [NSString stringWithFormat:@".%@.%@.tmp", cacheKey, NSUUID.UUID.UUIDString] isDirectory:YES];
    NSURL* temporaryBundle = [temporaryRoot URLByAppendingPathComponent:@"Guest.app" isDirectory:YES];
    [fileManager removeItemAtURL:temporaryRoot error:nil];

    // A cache-version change means dependency-routing or patch semantics changed.
    // Never use an already-patched closure as the source for a new version: an
    // old Mosaic install name may have lost the original provider identity, so
    // a second patch pass cannot be generally correct. Copy the canonical guest
    // once, patch/sign the full closure, then keep that result persistently warm.
    if (outputHandler != nil)
        outputHandler(@"Prima preparazione del bundle completo nella runner slot…");
    if (![fileManager createDirectoryAtURL:temporaryRoot withIntermediateDirectories:YES attributes:nil error:error] ||
        ![fileManager copyItemAtURL:[NSURL fileURLWithPath:bundlePath] toURL:temporaryBundle error:error]) {
        [fileManager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }

    if (nativeUIKit) {
        // Slot-specific transformed main images are source-side caches only;
        // never let them become part of the guest's visible application bundle.
        [fileManager removeItemAtPath:[temporaryBundle.path stringByAppendingPathComponent:kMobileRuntimeDirectory]
                               error:nil];
    }

    NSString* stagedMain = [temporaryBundle.path stringByAppendingPathComponent:executableRelative];
    NSDictionary* mainAttributes = [fileManager attributesOfItemAtPath:stagedMain error:nil];
    [fileManager removeItemAtPath:stagedMain error:nil];
    if (![fileManager copyItemAtPath:signedMainPath toPath:stagedMain error:error]) {
        [fileManager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }
    [fileManager setAttributes:@{NSFilePosixPermissions : mainAttributes[NSFilePosixPermissions] ?: @0755}
                  ofItemAtPath:stagedMain error:nil];

    NSError* identityError = nil;
    MOSAICSigningIdentity* identity = MOSAICLoadIdentityForGuests(&identityError);
    if (identity == nil) {
        if (error != nullptr) *error = identityError;
        [fileManager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }

    // Keep preparation failures strongly owned outside the per-file
    // autorelease pool. Writing an autoreleased NSError directly to the
    // caller's __autoreleasing NSError** from inside that pool leaves a
    // dangling pointer after the pool drains and before ARC write-back.
    __block NSError* preparationError = nil;
    NSDirectoryEnumerator<NSURL*>* enumerator = [fileManager
        enumeratorAtURL:temporaryBundle
 includingPropertiesForKeys:@[ NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey ]
                    options:NSDirectoryEnumerationSkipsHiddenFiles
               errorHandler:^BOOL(NSURL*, NSError* enumerationError) {
        if (preparationError == nil) preparationError = enumerationError;
        return NO;
    }];

    NSUInteger signedDependencyCount = 0;
    NSUInteger qtQPAReplacementCount = 0;
    NSUInteger msysRefreshCount = 0;
    for (NSURL* fileURL in enumerator) {
        @autoreleasepool {
            NSString* relative = [fileURL.path substringFromIndex:
                MIN(fileURL.path.length, temporaryBundle.path.length + 1)];
            const BOOL isMSysImage =
                [relative hasPrefix:@"Contents/Frameworks/MSys.framework/"] &&
                [relative.lastPathComponent isEqualToString:@"MSys"];
            if ([relative isEqualToString:executableRelative] ||
                [relative hasPrefix:@"Contents/Resources/Mosaic/"]) continue;
            // MSys is Mosaic-provided and must always track the current host
            // build: shim fixes (e.g. stitched oversized reservations) ship in
            // this binary, so it is refreshed even on reused prepared bundles.
            NSNumber* regular = nil;
            NSNumber* symbolic = nil;
            [fileURL getResourceValue:&regular forKey:NSURLIsRegularFileKey error:nil];
            [fileURL getResourceValue:&symbolic forKey:NSURLIsSymbolicLinkKey error:nil];
            if (!regular.boolValue || symbolic.boolValue) continue;

            NSData* image = OptionalARM64MachOSlice(fileURL.path);
            if (image == nil) continue;
            MOSAICMachOInfo* info = MOSAICParseMachO(image, nil);
            if (info == nil || (info.filetype != MH_EXECUTE && info.filetype != MH_DYLIB &&
                                info.filetype != MH_BUNDLE)) continue;

            const BOOL executableHandoffImage = info.filetype == MH_EXECUTE;
            NSString* qpaDiagnostic = nil;
            NSData* qpaReplacement = nil;
            if (!executableHandoffImage) {
                qpaReplacement = MOSAICQtQPAReplacementForGuestDylib(
                    image, relative, temporaryBundle, &qpaDiagnostic);
                if (qpaReplacement != nil) {
                    image = qpaReplacement;
                    ++qtQPAReplacementCount;
                    if (outputHandler != nil) {
                        outputHandler([NSString stringWithFormat:@"[MosaicQtQPA] %@",
                            qpaDiagnostic ?: @"native QPA selected"]);
                    }
                } else if (qpaDiagnostic.length > 0) {
                    if (outputHandler != nil) {
                        outputHandler([NSString stringWithFormat:@"[MosaicQtQPA] ERRORE: %@ — %@",
                            relative.lastPathComponent, qpaDiagnostic]);
                    }
                    preparationError = [NSError errorWithDomain:@"dev.mosaic.launch" code:22 userInfo:@{
                        NSLocalizedDescriptionKey : [NSString stringWithFormat:
                            @"Qt Cocoa non può essere avviato senza la facade Mosaic exact-minor: %@",
                            qpaDiagnostic]
                    }];
                    break;
                }
            }

            if (isMSysImage) {
                // Refresh MSys from the running host so guest processes always
                // execute the current Mosaic system-shim build.
                NSString* runnerMSys = [[NSBundle mainBundle].bundlePath
                    stringByAppendingPathComponent:@"Frameworks/MSys.framework/MSys"];
                NSData* msysReplacement = OptionalARM64MachOSlice(runnerMSys);
                if (msysReplacement != nil) {
                    image = msysReplacement;
                    ++msysRefreshCount;
                    if (outputHandler != nil) {
                        outputHandler(
                            @"[MosaicMSys] aggiornato alla build corrente dell'host");
                    }
                }
            }

            NSError* patchError = nil;
            NSString* imageName = executableHandoffImage
                ? [NSString stringWithFormat:@"guest-%@.dylib", relative.lastPathComponent] : @"";
            NSData* patched = executableHandoffImage
                ? MOSAICPatchGuestMachO(image, imageName, &patchError)
                : MOSAICPatchGuestDylibAtPath(image, relative, executableRelative, &patchError);
            image = nil;
            NSData* signedImage = patched != nil ? MOSAICSignGuestMachO(
                patched, identity, runnerExtensionIdentifier, &patchError) : nil;
            patched = nil;
            if (signedImage == nil && executableHandoffImage) {
                if (outputHandler != nil) outputHandler([NSString stringWithFormat:
                    @"SDK/runtime: helper non preparabile %@ (%@)", relative.lastPathComponent,
                    patchError.localizedDescription ?: @"layout non supportato"]);
                continue;
            }

            NSDictionary* attributes = [fileManager attributesOfItemAtPath:fileURL.path error:nil];
            if (signedImage == nil || !ReplaceFileAtomically(
                    signedImage, fileURL.path, attributes[NSFilePosixPermissions], &patchError)) {
                preparationError = [NSError errorWithDomain:@"dev.mosaic.launch" code:21 userInfo:@{
                    NSLocalizedDescriptionKey : [NSString stringWithFormat:
                        @"Preparazione di %@ fallita: %@", relative,
                        patchError.localizedDescription ?: @"errore sconosciuto"]
                }];
                break;
            }
            ++signedDependencyCount;
            if (outputHandler != nil &&
                (signedDependencyCount == 1 || signedDependencyCount % 200 == 0)) {
                outputHandler([NSString stringWithFormat:@"SDK/AOT: preparato %@ (%lu)",
                    relative.lastPathComponent, (unsigned long)signedDependencyCount]);
            }
        }
    }

    if (preparationError != nil) {
        if (error != nullptr) *error = preparationError;
        [fileManager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }

    if (![expectedReadyVersion writeToURL:[temporaryRoot URLByAppendingPathComponent:@"ready.version"]
                                   atomically:YES encoding:NSUTF8StringEncoding error:error]) {
        [fileManager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }
    [fileManager removeItemAtURL:cacheRoot error:nil];
    if (![fileManager moveItemAtURL:temporaryRoot toURL:cacheRoot error:error]) {
        [fileManager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }
    EvictStaleGuestBundleCaches(bundlesRoot, cacheKey);

    if (outputHandler != nil) {
        if (nativeUIKit) {
            outputHandler([NSString stringWithFormat:
                @"Bundle iOS/iPadOS Slot pronto: %lu immagini native firmate; componenti secondari preservati.",
                (unsigned long)signedDependencyCount]);
        } else {
            outputHandler([NSString stringWithFormat:
                @"Bundle AOT Slot pronto: %lu dipendenze native firmate, %lu Qt QPA sostituit%@.",
                (unsigned long)signedDependencyCount,
                (unsigned long)qtQPAReplacementCount,
                qtQPAReplacementCount == 1 ? @"o" : @"i"]);
        }
    }

    MOSAICPreparedGuestBundle* prepared = [[MOSAICPreparedGuestBundle alloc] init];
    prepared.bundleURL = cachedBundle;
    prepared.cacheKey = cacheKey;
    prepared.executableRelativePath = executableRelative;
    prepared.guestKind = guestKind;
    prepared.bundleIdentifier = layout.info[@"CFBundleIdentifier"];
    prepared.startupGracePeriod = nativeUIKit ? 1.0 :
        ([fileManager fileExistsAtPath:[cachedBundle.path stringByAppendingPathComponent:frameworksRelative]]
            ? 5.0 : 0.5);
    return prepared;
}
#endif
