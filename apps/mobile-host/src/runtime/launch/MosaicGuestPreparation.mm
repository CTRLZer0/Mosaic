/*
 * Mosaic — guest preparation pipeline.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Apple guest executable extraction/signing, dependency preparation,
 * platform-specific compatibility staging and generation-bound runner caching.
 * Changelog:
 * - 2026-08-31: isolate converted-main path anchoring from the shared Mach-O core and invalidate stale caches.
 * - 2026-08-31: preserve native embedded @executable_path semantics in staged UIKit bundles.
 * - 2026-08-31: add root-layout native iOS/iPadOS preparation to shared runner slots.
 */
#import "MosaicLaunchInternal.h"

#import <CoreFoundation/CFByteOrder.h>
#import <mach-o/fat.h>
#import <mach-o/loader.h>
#import <mach/machine.h>

#import "MosaicCertificate.h"
#import "MosaicMachO.h"
#import "MosaicQtQPAStaging.h"
#import "MosaicSigner.h"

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
static NSString* const kDylibCacheVersion = @"23";
// Version 42 subsumes mainline's safe re-signing cache generation and the
// native-mobile @executable_path -> loader-relative staging semantics.
static NSString* const kGuestBundleCacheVersion = @"42";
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

static NSData* GuestExecutableSlice(NSString* bundlePath, NSError** error) {
    NSString* executablePath = GuestExecutablePath(bundlePath);
    NSData* file = executablePath != nil
        ? [NSData dataWithContentsOfFile:executablePath options:NSDataReadingMappedIfSafe error:error]
        : nil;
    if (file.length < sizeof(uint32_t)) {
        if (error != nullptr && *error == nil) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:3 userInfo:@{
                NSLocalizedDescriptionKey : @"Eseguibile guest mancante o troncato."
            }];
        }
        return nil;
    }

    const uint8_t* bytes = static_cast<const uint8_t*>(file.bytes);
    const uint32_t magic = *reinterpret_cast<const uint32_t*>(bytes);
    if (magic == MH_MAGIC_64) {
        const auto* thin = reinterpret_cast<const mach_header_64*>(bytes);
        if (thin->cputype == CPU_TYPE_ARM64) return file;
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:4 userInfo:@{
                NSLocalizedDescriptionKey : @"L'eseguibile guest non è ARM64."
            }];
        }
        return nil;
    }
    if (magic != FAT_MAGIC && magic != FAT_CIGAM &&
        magic != FAT_MAGIC_64 && magic != FAT_CIGAM_64) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:4 userInfo:@{
                NSLocalizedDescriptionKey : @"L'eseguibile guest non è un Mach-O ARM64."
            }];
        }
        return nil;
    }

    const BOOL swapped = magic == FAT_CIGAM || magic == FAT_CIGAM_64;
    const BOOL wide = magic == FAT_MAGIC_64 || magic == FAT_CIGAM_64;
    const auto* header = reinterpret_cast<const fat_header*>(bytes);
    const uint32_t count = swapped ? CFSwapInt32BigToHost(header->nfat_arch) : header->nfat_arch;
    const uint64_t tableSize = sizeof(fat_header) +
        static_cast<uint64_t>(count) * (wide ? sizeof(fat_arch_64) : sizeof(fat_arch));
    if (count == 0 || count > 64 || tableSize > file.length) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:5 userInfo:@{
                NSLocalizedDescriptionKey : @"Tabella universal Mach-O non valida."
            }];
        }
        return nil;
    }

    for (uint32_t index = 0; index < count; ++index) {
        uint32_t cpuType = 0;
        uint64_t offset = 0;
        uint64_t size = 0;
        if (wide) {
            const auto* arch = reinterpret_cast<const fat_arch_64*>(bytes + sizeof(fat_header)) + index;
            cpuType = swapped ? CFSwapInt32BigToHost(arch->cputype) : arch->cputype;
            offset = swapped ? CFSwapInt64BigToHost(arch->offset) : arch->offset;
            size = swapped ? CFSwapInt64BigToHost(arch->size) : arch->size;
        } else {
            const auto* arch = reinterpret_cast<const fat_arch*>(bytes + sizeof(fat_header)) + index;
            cpuType = swapped ? CFSwapInt32BigToHost(arch->cputype) : arch->cputype;
            offset = swapped ? CFSwapInt32BigToHost(arch->offset) : arch->offset;
            size = swapped ? CFSwapInt32BigToHost(arch->size) : arch->size;
        }
        if (cpuType != CPU_TYPE_ARM64) continue;
        if (offset > file.length || size > file.length - offset) break;
        return [file subdataWithRange:NSMakeRange(static_cast<NSUInteger>(offset),
                                                   static_cast<NSUInteger>(size))];
    }

    if (error != nullptr) {
        *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:6 userInfo:@{
            NSLocalizedDescriptionKey : @"Il bundle non contiene una slice ARM64."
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
    if (data.length < sizeof(mach_header_64)) return NO;
    const auto* header = static_cast<const mach_header_64*>(data.bytes);
    if (header->magic != MH_MAGIC_64 || header->filetype != MH_DYLIB) return NO;
    if ((header->flags & kMHNoDynamicAccess) != 0 ||
        header->sizeofcmds > data.length - sizeof(*header)) return NO;

    const uint8_t* cursor = static_cast<const uint8_t*>(data.bytes) + sizeof(*header);
    const uint8_t* commandsEnd = cursor + header->sizeofcmds;
    BOOL hasValidInstallName = NO;
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        if (static_cast<size_t>(commandsEnd - cursor) < sizeof(load_command)) return NO;
        const auto* command = reinterpret_cast<const load_command*>(cursor);
        if (command->cmdsize < sizeof(load_command) ||
            command->cmdsize > static_cast<uint32_t>(commandsEnd - cursor)) return NO;
        if (command->cmd == LC_ID_DYLIB) {
            if (command->cmdsize < sizeof(dylib_command)) return NO;
            const auto* dylib = reinterpret_cast<const dylib_command*>(cursor);
            const uint32_t nameOffset = dylib->dylib.name.offset;
            if (nameOffset >= command->cmdsize ||
                std::memchr(cursor + nameOffset, '\0', command->cmdsize - nameOffset) == nullptr) return NO;
            hasValidInstallName = YES;
        }
        cursor += command->cmdsize;
    }
    return cursor == commandsEnd && hasValidInstallName;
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
    if (file.length < sizeof(mach_header_64)) return nil;
    const uint8_t* bytes = static_cast<const uint8_t*>(file.bytes);
    const uint32_t magic = *reinterpret_cast<const uint32_t*>(bytes);
    if (magic == MH_MAGIC_64) {
        const auto* header = reinterpret_cast<const mach_header_64*>(bytes);
        return header->cputype == CPU_TYPE_ARM64 ? file : nil;
    }
    if (magic != FAT_MAGIC && magic != FAT_CIGAM && magic != FAT_MAGIC_64 && magic != FAT_CIGAM_64)
        return nil;

    const BOOL swapped = magic == FAT_CIGAM || magic == FAT_CIGAM_64;
    const BOOL wide = magic == FAT_MAGIC_64 || magic == FAT_CIGAM_64;
    const auto* header = reinterpret_cast<const fat_header*>(bytes);
    const uint32_t count = swapped ? CFSwapInt32BigToHost(header->nfat_arch) : header->nfat_arch;
    const uint64_t tableSize = sizeof(fat_header) +
        static_cast<uint64_t>(count) * (wide ? sizeof(fat_arch_64) : sizeof(fat_arch));
    if (count == 0 || count > 64 || tableSize > file.length) return nil;

    for (uint32_t index = 0; index < count; ++index) {
        uint32_t cpuType = 0;
        uint64_t offset = 0;
        uint64_t size = 0;
        if (wide) {
            const auto* arch = reinterpret_cast<const fat_arch_64*>(bytes + sizeof(fat_header)) + index;
            cpuType = swapped ? CFSwapInt32BigToHost(arch->cputype) : arch->cputype;
            offset = swapped ? CFSwapInt64BigToHost(arch->offset) : arch->offset;
            size = swapped ? CFSwapInt64BigToHost(arch->size) : arch->size;
        } else {
            const auto* arch = reinterpret_cast<const fat_arch*>(bytes + sizeof(fat_header)) + index;
            cpuType = swapped ? CFSwapInt32BigToHost(arch->cputype) : arch->cputype;
            offset = swapped ? CFSwapInt32BigToHost(arch->offset) : arch->offset;
            size = swapped ? CFSwapInt32BigToHost(arch->size) : arch->size;
        }
        if (cpuType == CPU_TYPE_ARM64 && offset <= file.length && size <= file.length - offset)
            return [file subdataWithRange:NSMakeRange(static_cast<NSUInteger>(offset),
                                                       static_cast<NSUInteger>(size))];
    }
    return nil;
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

static NSURL* ReusableGuestBundleCacheRoot(NSURL* bundlesRoot, NSString* cacheKey) {
    if (bundlesRoot == nil || cacheKey.length == 0) return nil;
    NSString* family = GuestBundleCacheFamilyPrefix(cacheKey);
    if (family.length == 0) return nil;
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSArray<NSURL*>* items = [fileManager contentsOfDirectoryAtURL:bundlesRoot
        includingPropertiesForKeys:nil options:NSDirectoryEnumerationSkipsHiddenFiles error:nil];
    for (NSURL* item in items) {
        NSString* name = item.lastPathComponent;
        if ([name isEqualToString:cacheKey] || ![name hasPrefix:family]) continue;
        if ([fileManager fileExistsAtPath:[item.path stringByAppendingPathComponent:@"Guest.app"]])
            return item;
    }
    return nil;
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
                NSLocalizedDescriptionKey : @"Impossibile scrivere il guest firmato."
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
                NSLocalizedDescriptionKey : @"Il contenitore della runner slot non è accessibile."
            }];
        }
        return nil;
    }

    GuestBundleLayout layout;
    if (!InspectGuestBundle(bundlePath, layout, error)) return nil;
    const BOOL nativeUIKit = layout.nativeUIKit;
    NSString* guestKind = nativeUIKit ? MOSAICGuestKindUIKit : MOSAICGuestKindMacOS;
    NSString* cacheKey = GuestBundleCacheKey(bundlePath);
    NSURL* cacheRoot = [[groupURL URLByAppendingPathComponent:@"MosaicRunner/bundles" isDirectory:YES]
        URLByAppendingPathComponent:cacheKey isDirectory:YES];
    NSURL* cachedBundle = [cacheRoot URLByAppendingPathComponent:@"Guest.app" isDirectory:YES];
    NSURL* marker = [cacheRoot URLByAppendingPathComponent:@"ready.version"];
    NSString* readyVersion = [NSString stringWithContentsOfURL:marker encoding:NSUTF8StringEncoding error:nil];
    NSString* executableRelative = layout.executableRelativePath;
    NSString* frameworksRelative = nativeUIKit ? @"Frameworks" : @"Contents/Frameworks";
    NSURL* bundlesRoot = cacheRoot.URLByDeletingLastPathComponent;
    if ([readyVersion isEqualToString:kGuestBundleCacheVersion] &&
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
    NSURL* reusableRoot = nativeUIKit ? nil : ReusableGuestBundleCacheRoot(bundlesRoot, cacheKey);
    NSURL* temporaryRoot = [bundlesRoot URLByAppendingPathComponent:
        [NSString stringWithFormat:@".%@.%@.tmp", cacheKey, NSUUID.UUID.UUIDString] isDirectory:YES];
    NSURL* temporaryBundle = [temporaryRoot URLByAppendingPathComponent:@"Guest.app" isDirectory:YES];
    [fileManager removeItemAtURL:temporaryRoot error:nil];
    BOOL reusedPreparedBundle = NO;
    if (reusableRoot != nil &&
        [fileManager moveItemAtURL:reusableRoot toURL:temporaryRoot error:nil] &&
        [fileManager fileExistsAtPath:temporaryBundle.path]) {
        reusedPreparedBundle = YES;
        if (outputHandler != nil)
            outputHandler(@"Aggiornamento compatibilità sul bundle già preparato…");
    } else if (outputHandler != nil) {
        outputHandler(nativeUIKit
            ? @"Preparazione bundle iOS/iPadOS nella runner slot…"
            : @"Prima preparazione del bundle completo nella runner slot…");
    }
    if (!reusedPreparedBundle) {
        if (![fileManager createDirectoryAtURL:temporaryRoot withIntermediateDirectories:YES attributes:nil error:error] ||
            ![fileManager copyItemAtURL:[NSURL fileURLWithPath:bundlePath] toURL:temporaryBundle error:error]) {
            [fileManager removeItemAtURL:temporaryRoot error:nil];
            return nil;
        }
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

    NSString* reusedQPAGiagnostic = nil;
    NSData* reusedQPAReplacement = (!nativeUIKit && reusedPreparedBundle)
        ? MOSAICQtQPAReplacementForGuestBundle(temporaryBundle, &reusedQPAGiagnostic)
        : nil;
    if (!nativeUIKit && reusedPreparedBundle && reusedQPAReplacement == nil) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:22 userInfo:@{
                NSLocalizedDescriptionKey : [NSString stringWithFormat:
                    @"Aggiornamento della facade Qt QPA fallito: %@",
                    reusedQPAGiagnostic ?: @"facade exact-minor non disponibile"]
            }];
        }
        [fileManager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }

    NSDirectoryEnumerator<NSURL*>* enumerator = [fileManager
        enumeratorAtURL:temporaryBundle
 includingPropertiesForKeys:@[ NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey ]
                    options:NSDirectoryEnumerationSkipsHiddenFiles
               errorHandler:^BOOL(NSURL*, NSError* enumerationError) {
        if (error != nullptr && *error == nil) *error = enumerationError;
        return NO;
    }];

    NSUInteger signedDependencyCount = 0;
    NSUInteger qtQPAReplacementCount = 0;
    for (NSURL* fileURL in enumerator) {
        @autoreleasepool {
            NSString* relative = [fileURL.path substringFromIndex:
                MIN(fileURL.path.length, temporaryBundle.path.length + 1)];
            if ([relative isEqualToString:executableRelative] ||
                [relative hasPrefix:@"Contents/Resources/Mosaic/"] ||
                [relative hasPrefix:[kMobileRuntimeDirectory stringByAppendingString:@"/"]]) continue;
            // App extensions, App Clips and Watch components keep their original
            // binaries until Mosaic provides their dedicated lifecycle/process
            // model. Re-signing or executable-to-dylib conversion here would
            // make preserved secondary bundles less faithful without making
            // them runnable.
            if (nativeUIKit && NativeUIKitSecondaryBundleRelativePath(relative)) continue;
            if (reusedPreparedBundle &&
                ![relative.lastPathComponent isEqualToString:@"libqcocoa.dylib"] &&
                ![relative.lastPathComponent isEqualToString:@"qcocoa.dylib"]) continue;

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
            if (!nativeUIKit && !executableHandoffImage) {
                if (reusedPreparedBundle) {
                    qpaReplacement = reusedQPAReplacement;
                    qpaDiagnostic = reusedQPAGiagnostic;
                } else {
                    qpaReplacement = MOSAICQtQPAReplacementForGuestDylib(
                        image, relative, &qpaDiagnostic);
                }
                if (qpaReplacement != nil) {
                    image = qpaReplacement;
                    info = MOSAICParseMachO(image, nil);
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
                    if (error != nullptr) {
                        *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:22 userInfo:@{
                            NSLocalizedDescriptionKey : [NSString stringWithFormat:
                                @"Qt Cocoa non può essere avviato senza la facade Mosaic exact-minor: %@",
                                qpaDiagnostic]
                        }];
                    }
                    [fileManager removeItemAtURL:temporaryRoot error:nil];
                    return nil;
                }
            }

            NSError* patchError = nil;
            NSData* patched = nil;
            if (executableHandoffImage) {
                NSString* imageName = [NSString stringWithFormat:@"guest-%@.dylib",
                    relative.lastPathComponent];
                NSData* converted = MOSAICPatchGuestMachO(image, imageName, &patchError);
                patched = converted != nil
                    ? MOSAICPatchConvertedGuestExecutablePaths(converted, &patchError) : nil;
            } else if (nativeUIKit) {
                // Native frameworks target the correct Apple platform already;
                // only restore @executable_path semantics relative to Guest.app.
                patched = MOSAICPatchNativeEmbeddedMachO(image, relative, &patchError);
            } else {
                patched = MOSAICPatchGuestDylib(image, &patchError);
            }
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
                if (error != nullptr) {
                    *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:21 userInfo:@{
                        NSLocalizedDescriptionKey : [NSString stringWithFormat:
                            @"Preparazione di %@ fallita: %@", relative,
                            patchError.localizedDescription ?: @"errore sconosciuto"]
                    }];
                }
                [fileManager removeItemAtURL:temporaryRoot error:nil];
                return nil;
            }
            ++signedDependencyCount;
            if (outputHandler != nil &&
                (reusedPreparedBundle || signedDependencyCount == 1 ||
                 signedDependencyCount % 200 == 0)) {
                outputHandler([NSString stringWithFormat:@"SDK/runtime: preparato %@ (%lu)",
                    relative.lastPathComponent, (unsigned long)signedDependencyCount]);
            }
        }
    }

    if (error != nullptr && *error != nil) {
        [fileManager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }
    if (![kGuestBundleCacheVersion writeToURL:[temporaryRoot URLByAppendingPathComponent:@"ready.version"]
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
