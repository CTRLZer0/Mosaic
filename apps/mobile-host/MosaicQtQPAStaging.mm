/*
 * Mosaic — Qt QPA guest staging.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicQtQPAStaging.h"

#include <mosaic/compatibility/QtPlatformBackend.h>

#include <CoreFoundation/CFByteOrder.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <mach/machine.h>

#include <algorithm>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace {

using mosaic::compatibility::QtVersion;

static NSError* StagingError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.qt-qpa-staging"
                               code:code
                           userInfo:@{NSLocalizedDescriptionKey: message ?: @"Qt QPA staging failed"}];
}

static NSData* ARM64Slice(NSData* file) {
    if (file.length < sizeof(uint32_t)) return nil;
    const auto* bytes = static_cast<const uint8_t*>(file.bytes);
    const uint32_t magic = *reinterpret_cast<const uint32_t*>(bytes);
    if (magic == MH_MAGIC_64) {
        if (file.length < sizeof(mach_header_64)) return nil;
        const auto* header = reinterpret_cast<const mach_header_64*>(bytes);
        return header->cputype == CPU_TYPE_ARM64 ? file : nil;
    }

    const bool fat32 = magic == FAT_MAGIC || magic == FAT_CIGAM;
    const bool fat64 = magic == FAT_MAGIC_64 || magic == FAT_CIGAM_64;
    if (!fat32 && !fat64) return nil;
    if (file.length < sizeof(fat_header)) return nil;

    const bool swapped = magic == FAT_CIGAM || magic == FAT_CIGAM_64;
    const auto* header = reinterpret_cast<const fat_header*>(bytes);
    const uint32_t count = swapped ? CFSwapInt32BigToHost(header->nfat_arch) : header->nfat_arch;
    if (count == 0 || count > 64) return nil;

    const size_t entrySize = fat64 ? sizeof(fat_arch_64) : sizeof(fat_arch);
    if (count > (SIZE_MAX - sizeof(fat_header)) / entrySize) return nil;
    const size_t tableSize = sizeof(fat_header) + static_cast<size_t>(count) * entrySize;
    if (tableSize > file.length) return nil;

    for (uint32_t index = 0; index < count; ++index) {
        uint32_t cpu = 0;
        uint64_t offset = 0;
        uint64_t size = 0;
        if (fat64) {
            const auto* arch = reinterpret_cast<const fat_arch_64*>(bytes + sizeof(fat_header)) + index;
            cpu = swapped ? CFSwapInt32BigToHost(arch->cputype) : arch->cputype;
            offset = swapped ? CFSwapInt64BigToHost(arch->offset) : arch->offset;
            size = swapped ? CFSwapInt64BigToHost(arch->size) : arch->size;
        } else {
            const auto* arch = reinterpret_cast<const fat_arch*>(bytes + sizeof(fat_header)) + index;
            cpu = swapped ? CFSwapInt32BigToHost(arch->cputype) : arch->cputype;
            offset = swapped ? CFSwapInt32BigToHost(arch->offset) : arch->offset;
            size = swapped ? CFSwapInt32BigToHost(arch->size) : arch->size;
        }
        if (cpu != CPU_TYPE_ARM64 || offset > file.length || size > file.length - offset) continue;
        return [file subdataWithRange:NSMakeRange(static_cast<NSUInteger>(offset),
                                                   static_cast<NSUInteger>(size))];
    }
    return nil;
}

static std::optional<QtVersion> QtCoreVersionFromMachO(NSData* image) {
    if (image.length < sizeof(mach_header_64)) return std::nullopt;
    const auto* bytes = static_cast<const uint8_t*>(image.bytes);
    const auto* header = reinterpret_cast<const mach_header_64*>(bytes);
    if (header->magic != MH_MAGIC_64 || header->cputype != CPU_TYPE_ARM64) return std::nullopt;
    if (header->sizeofcmds > image.length - sizeof(mach_header_64)) return std::nullopt;

    const uint8_t* cursor = bytes + sizeof(mach_header_64);
    const uint8_t* end = cursor + header->sizeofcmds;
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        if (static_cast<size_t>(end - cursor) < sizeof(load_command)) return std::nullopt;
        const auto* command = reinterpret_cast<const load_command*>(cursor);
        if (command->cmdsize < sizeof(load_command) || command->cmdsize > static_cast<uint32_t>(end - cursor))
            return std::nullopt;
        if (command->cmd == LC_ID_DYLIB || command->cmd == LC_LOAD_DYLIB ||
            command->cmd == LC_LOAD_WEAK_DYLIB || command->cmd == LC_REEXPORT_DYLIB) {
            if (command->cmdsize >= sizeof(dylib_command)) {
                const auto* dylib = reinterpret_cast<const dylib_command*>(cursor);
                const uint32_t nameOffset = dylib->dylib.name.offset;
                if (nameOffset < command->cmdsize) {
                    const char* name = reinterpret_cast<const char*>(cursor + nameOffset);
                    const size_t maximum = command->cmdsize - nameOffset;
                    if (std::memchr(name, '\0', maximum) != nullptr) {
                        const std::string_view identity(name);
                        if (identity.find("QtCore") != std::string_view::npos ||
                            identity.find("Qt6Core") != std::string_view::npos) {
                            const QtVersion version = mosaic::compatibility::decodeMachODylibVersion(
                                dylib->dylib.current_version);
                            if (version.major == 6) return version;
                        }
                    }
                }
            }
        }
        cursor += command->cmdsize;
    }
    return std::nullopt;
}

static std::optional<QtVersion> DetectGuestQtVersion(NSURL* bundleURL) {
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSDirectoryEnumerator<NSURL*>* enumerator = [fileManager
        enumeratorAtURL:bundleURL
 includingPropertiesForKeys:@[NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey]
                    options:NSDirectoryEnumerationSkipsHiddenFiles
               errorHandler:^BOOL(NSURL*, NSError*) { return YES; }];

    // Prefer the QtCore image itself. If a bundle has a non-standard layout,
    // any linked Qt image can still prove the exact QtCore current_version.
    std::optional<QtVersion> linkedVersion;
    for (NSURL* url in enumerator) {
        NSNumber* regular = nil;
        NSNumber* symbolic = nil;
        [url getResourceValue:&regular forKey:NSURLIsRegularFileKey error:nil];
        [url getResourceValue:&symbolic forKey:NSURLIsSymbolicLinkKey error:nil];
        if (!regular.boolValue || symbolic.boolValue) continue;
        NSData* file = [NSData dataWithContentsOfURL:url options:NSDataReadingMappedIfSafe error:nil];
        NSData* image = file != nil ? ARM64Slice(file) : nil;
        if (image == nil) continue;
        const auto version = QtCoreVersionFromMachO(image);
        if (!version.has_value()) continue;
        NSString* name = url.lastPathComponent.lowercaseString;
        if ([name containsString:@"qtcore"] || [name containsString:@"qt6core"])
            return version;
        if (!linkedVersion.has_value()) linkedVersion = version;
    }
    return linkedVersion;
}

static NSArray<NSURL*>* CocoaPlatformPlugins(NSURL* bundleURL) {
    NSMutableArray<NSURL*>* result = [NSMutableArray array];
    NSDirectoryEnumerator<NSURL*>* enumerator = [NSFileManager.defaultManager
        enumeratorAtURL:bundleURL
 includingPropertiesForKeys:@[NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey]
                    options:NSDirectoryEnumerationSkipsHiddenFiles
               errorHandler:^BOOL(NSURL*, NSError*) { return YES; }];
    for (NSURL* url in enumerator) {
        NSNumber* regular = nil;
        NSNumber* symbolic = nil;
        [url getResourceValue:&regular forKey:NSURLIsRegularFileKey error:nil];
        [url getResourceValue:&symbolic forKey:NSURLIsSymbolicLinkKey error:nil];
        if (!regular.boolValue || symbolic.boolValue) continue;
        const std::string path = url.path.UTF8String ?: "";
        if (mosaic::compatibility::isQtCocoaPlatformPluginPath(path)) [result addObject:url];
    }
    return result;
}

static NSURL* PackagedFacadeForFamily(NSString* family) {
    if (family.length == 0) return nil;
    NSURL* resources = NSBundle.mainBundle.resourceURL;
    if (resources == nil) return nil;
    return [[[[resources URLByAppendingPathComponent:@"MosaicQtQPA" isDirectory:YES]
              URLByAppendingPathComponent:family isDirectory:YES]
             URLByAppendingPathComponent:@"platforms" isDirectory:YES]
            URLByAppendingPathComponent:@"libqmosaic.dylib" isDirectory:NO];
}

static std::vector<std::string> PackagedFamilies(void) {
    std::vector<std::string> families;
    for (NSString* family in @[@"6.8", @"6.9", @"6.10", @"6.11"]) {
        NSURL* facade = PackagedFacadeForFamily(family);
        if (facade != nil && [NSFileManager.defaultManager fileExistsAtPath:facade.path])
            families.emplace_back(family.UTF8String);
    }
    return families;
}

static BOOL CopyFacade(NSURL* facade, NSURL* destination, NSError** error) {
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSData* facadeBytes = [NSData dataWithContentsOfURL:facade options:NSDataReadingMappedIfSafe error:error];
    if (facadeBytes == nil) return NO;
    // Validate that the packaged artifact contains an arm64 Mach-O before
    // touching the guest. The normal guest preparation pass will later thin,
    // patch and sign the image just like every other Qt plugin.
    if (ARM64Slice(facadeBytes) == nil) {
        if (error != nullptr) *error = StagingError(4, @"Packaged Mosaic Qt QPA facade has no arm64 Mach-O slice.");
        return NO;
    }

    NSDictionary* attributes = [fileManager attributesOfItemAtPath:destination.path error:nil];
    NSNumber* permissions = attributes[NSFilePosixPermissions] ?: @0755;
    NSURL* temporary = [[destination URLByDeletingLastPathComponent]
        URLByAppendingPathComponent:[NSString stringWithFormat:@".%@.%@.tmp",
            destination.lastPathComponent, NSUUID.UUID.UUIDString]];
    if (![facadeBytes writeToURL:temporary options:NSDataWritingAtomic error:error]) return NO;
    [fileManager setAttributes:@{NSFilePosixPermissions: permissions} ofItemAtPath:temporary.path error:nil];
    if (![fileManager removeItemAtURL:destination error:error]) {
        [fileManager removeItemAtURL:temporary error:nil];
        return NO;
    }
    if (![fileManager moveItemAtURL:temporary toURL:destination error:error]) {
        [fileManager removeItemAtURL:temporary error:nil];
        return NO;
    }
    return YES;
}

}  // namespace

BOOL MOSAICStageQtPlatformBackend(NSURL* guestBundleURL,
                                  void (^outputHandler)(NSString*),
                                  NSError** error) {
    if (guestBundleURL == nil) return YES;
    const char* disabled = std::getenv("MOSAIC_QT_QPA_DISABLE");
    if (disabled != nullptr && (std::strcmp(disabled, "1") == 0 ||
                                std::strcmp(disabled, "true") == 0)) {
        if (outputHandler != nil) outputHandler(@"[MosaicQtQPA] native QPA disabled by process policy");
        return YES;
    }

    NSArray<NSURL*>* cocoaPlugins = CocoaPlatformPlugins(guestBundleURL);
    if (cocoaPlugins.count == 0) return YES;

    const auto version = DetectGuestQtVersion(guestBundleURL);
    if (!version.has_value()) {
        if (outputHandler != nil)
            outputHandler(@"[MosaicQtQPA] qcocoa found but QtCore version could not be proven; keeping qcocoa");
        return YES;
    }

    const auto packaged = PackagedFamilies();
    const auto plan = mosaic::compatibility::planQtPlatformBackend(*version, packaged);
    NSString* versionText = [NSString stringWithFormat:@"%u.%u.%u",
        version->major, version->minor, version->patch];
    if (!plan.supportedFamily) {
        if (outputHandler != nil)
            outputHandler([NSString stringWithFormat:
                @"[MosaicQtQPA] Qt %@ has no explicit QPA ABI family; keeping qcocoa", versionText]);
        return YES;
    }
    if (!plan.packagedFacadeAvailable) {
        if (outputHandler != nil)
            outputHandler([NSString stringWithFormat:
                @"[MosaicQtQPA] Qt %@ detected but facade %@ is not packaged; keeping qcocoa",
                versionText, [NSString stringWithUTF8String:plan.family.c_str()]]);
        return YES;
    }

    NSString* family = [NSString stringWithUTF8String:plan.family.c_str()];
    NSURL* facade = PackagedFacadeForFamily(family);
    if (facade == nil) return YES;

    for (NSURL* plugin in cocoaPlugins) {
        NSError* copyError = nil;
        if (!CopyFacade(facade, plugin, &copyError)) {
            if (error != nullptr) *error = copyError ?: StagingError(5, @"Unable to stage Mosaic Qt QPA facade.");
            return NO;
        }
    }

    if (outputHandler != nil) {
        outputHandler([NSString stringWithFormat:
            @"[MosaicQtQPA] Qt %@ -> native Mosaic QPA %@ (%lu qcocoa replacement%@)",
            versionText, family, (unsigned long)cocoaPlugins.count,
            cocoaPlugins.count == 1 ? @"" : @"s"]);
    }
    return YES;
}
