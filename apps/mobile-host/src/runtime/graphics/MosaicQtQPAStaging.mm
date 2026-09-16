/*
 * Mosaic — Qt QPA guest staging.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: exact-minor qcocoa substitution using packaged Mosaic QPA facades.
 */
#import "MosaicQtQPAStaging.h"
#import "MosaicQtQPAResolver.h"
#include "MosaicMachOInspection.h"
#import "MosaicLocalization.h"

#include <mosaic/platform/Crypto.h>
#include <mosaic/compatibility/QtPlatformBackend.h>

#include <CoreFoundation/CFByteOrder.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <mach/machine.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <strings.h>
#include <utility>
#include <vector>

namespace {

using mosaic::compatibility::QtVersion;

static NSError* StagingError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.qt-qpa-staging"
                               code:code
                           userInfo:@{NSLocalizedDescriptionKey: message ?: MOSAICL(@"errors.qt_qpa_staging")}];
}

static NSString* SHA256Hex(NSData* data) {
    if (data == nil) return nil;
    const auto bytes = std::span<const uint8_t>(
        static_cast<const uint8_t*>(data.bytes), static_cast<size_t>(data.length));
    const std::string digest = mosaic::platform::sha256Hex(bytes);
    return [NSString stringWithUTF8String:digest.c_str()];
}

static std::span<const uint8_t> DataBytes(NSData* data) {
    return std::span<const uint8_t>(static_cast<const uint8_t*>(data.bytes),
                                    static_cast<size_t>(data.length));
}

static NSData* ARM64Slice(NSData* file) {
    if (file == nil) return nil;
    const auto slice = mosaic::mobile::macho_inspection::arm64Slice(DataBytes(file));
    if (!slice.has_value()) return nil;
    if (slice->offset == 0 && slice->size == static_cast<size_t>(file.length)) return file;
    return [file subdataWithRange:NSMakeRange(static_cast<NSUInteger>(slice->offset),
                                               static_cast<NSUInteger>(slice->size))];
}

static std::optional<QtVersion> QtCoreVersionFromMachO(NSData* image) {
    if (image == nil) return std::nullopt;
    const auto currentVersion = mosaic::mobile::macho_inspection::qtCoreCurrentVersion(DataBytes(image));
    if (!currentVersion.has_value()) return std::nullopt;
    const QtVersion version = mosaic::compatibility::decodeMachODylibVersion(*currentVersion);
    return version.major == 6 ? std::optional<QtVersion>(version) : std::nullopt;
}

static bool IsQCocoaMachO(NSData* image) {
    return image != nil && mosaic::mobile::macho_inspection::isQCocoa(DataBytes(image));
}

static BOOL FailStagingClosed(void (^outputHandler)(NSString*), NSError** error,
                              NSInteger code, NSString* line, NSString* detail) {
    if (outputHandler != nil) outputHandler(line);
    if (error != nullptr) *error = StagingError(code, detail);
    return NO;
}

static bool PathIdentifiesQCocoa(NSString* path) {
    if (path.length == 0) return false;
    const char* utf8 = path.UTF8String;
    return utf8 != nullptr && mosaic::compatibility::isQtCocoaPlatformPluginPath(utf8);
}

static NSArray<NSURL*>* CocoaPlatformPlugins(NSURL* bundleURL);

static std::optional<QtVersion> DetectGuestQtVersion(NSURL* bundleURL) {
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSDirectoryEnumerator<NSURL*>* enumerator = [fileManager
        enumeratorAtURL:bundleURL
 includingPropertiesForKeys:@[NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey]
                    options:NSDirectoryEnumerationSkipsHiddenFiles
               errorHandler:^BOOL(NSURL*, NSError*) { return YES; }];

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
    if (linkedVersion.has_value()) return linkedVersion;

    // Some packaged desktop applications keep Qt under nested Resources/lib
    // trees whose metadata does not enumerate reliably through FileProvider/VFS.
    // qcocoa itself links against QtCore/QtGui with the exact current_version,
    // so use the plugin Mach-O as authoritative fallback evidence.
    for (NSURL* pluginURL in CocoaPlatformPlugins(bundleURL)) {
        NSData* plugin = [NSData dataWithContentsOfURL:pluginURL options:NSDataReadingMappedIfSafe error:nil];
        NSData* image = plugin != nil ? ARM64Slice(plugin) : nil;
        const auto version = image != nil ? QtCoreVersionFromMachO(image) : std::nullopt;
        if (version.has_value()) return version;
    }
    return std::nullopt;
}

static bool DataContainsASCII(NSData* data, std::string_view needle) {
    if (data == nil || needle.empty() || data.length < needle.size()) return false;
    const auto* begin = static_cast<const uint8_t*>(data.bytes);
    const auto* end = begin + data.length;
    return std::search(begin, end, needle.begin(), needle.end()) != end;
}

static NSData* QtGuiImageNearCocoaPlugin(NSURL* pluginURL) {
    if (pluginURL == nil) return nil;
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSArray<NSString*>* dylibNames = @[
        @"libQt6Gui.dylib", @"libQt6Gui.6.dylib",
        @"libQt6Gui.6.11.dylib", @"libQt6Gui.6.10.dylib",
        @"libQt6Gui.6.9.dylib", @"libQt6Gui.6.8.dylib",
        @"libQt6Gui.6.7.dylib", @"libQt6Gui.6.6.dylib",
        @"libQt6Gui.6.5.dylib"
    ];
    NSURL* cursor = [pluginURL URLByDeletingLastPathComponent];
    for (NSUInteger depth = 0; cursor != nil && depth < 7; ++depth) {
        NSMutableArray<NSURL*>* candidates = [NSMutableArray array];
        for (NSString* name in dylibNames) {
            [candidates addObject:[cursor URLByAppendingPathComponent:name]];
            [candidates addObject:[[cursor URLByAppendingPathComponent:@"lib" isDirectory:YES]
                                   URLByAppendingPathComponent:name]];
        }
        NSURL* frameworks = [cursor URLByAppendingPathComponent:@"Frameworks" isDirectory:YES];
        [candidates addObject:[[[frameworks URLByAppendingPathComponent:@"QtGui.framework" isDirectory:YES]
                                URLByAppendingPathComponent:@"Versions/A" isDirectory:YES]
                               URLByAppendingPathComponent:@"QtGui"]];
        [candidates addObject:[[frameworks URLByAppendingPathComponent:@"QtGui.framework" isDirectory:YES]
                               URLByAppendingPathComponent:@"QtGui"]];
        for (NSURL* candidate in candidates) {
            if (![fileManager fileExistsAtPath:candidate.path]) continue;
            NSData* file = [NSData dataWithContentsOfURL:candidate options:NSDataReadingMappedIfSafe error:nil];
            NSData* image = file != nil ? ARM64Slice(file) : nil;
            if (DataContainsASCII(image, "QPlatformIntegration")) return image;
        }
        NSURL* parent = [cursor URLByDeletingLastPathComponent];
        if (parent == nil || [parent.path isEqualToString:cursor.path]) break;
        cursor = parent;
    }
    return nil;
}

static NSData* DetectGuestQtGuiImage(NSURL* bundleURL) {
    NSDirectoryEnumerator<NSURL*>* enumerator = [NSFileManager.defaultManager
        enumeratorAtURL:bundleURL
 includingPropertiesForKeys:@[NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey]
                    options:NSDirectoryEnumerationSkipsHiddenFiles
               errorHandler:^BOOL(NSURL*, NSError*) { return YES; }];
    for (NSURL* url in enumerator) {
        NSString* name = url.lastPathComponent.lowercaseString;
        if (![name containsString:@"qtgui"] && ![url.path.lowercaseString containsString:@"qtgui.framework"]) continue;
        NSNumber* regular = nil;
        NSNumber* symbolic = nil;
        [url getResourceValue:&regular forKey:NSURLIsRegularFileKey error:nil];
        [url getResourceValue:&symbolic forKey:NSURLIsSymbolicLinkKey error:nil];
        if (!regular.boolValue || symbolic.boolValue) continue;
        NSData* image = ARM64Slice([NSData dataWithContentsOfURL:url options:NSDataReadingMappedIfSafe error:nil]);
        if (DataContainsASCII(image, "QPlatformIntegration")) return image;
    }
    for (NSURL* pluginURL in CocoaPlatformPlugins(bundleURL)) {
        NSData* image = QtGuiImageNearCocoaPlugin(pluginURL);
        if (image != nil) return image;
    }
    return nil;
}

static NSArray<NSString*>* DetectDisabledQPAFeatures(NSURL* bundleURL) {
    NSData* qtGui = DetectGuestQtGuiImage(bundleURL);
    if (qtGui == nil) return nil;
    const std::pair<NSString*, std::string_view> probes[] = {
        {@"vulkan", "createPlatformVulkanInstance"},
        {@"opengl", "createPlatformOpenGLContext"},
        {@"clipboard", "QPlatformIntegration9clipboard"},
        {@"draganddrop", "QPlatformIntegration4drag"},
        {@"accessibility", "QPlatformIntegration13accessibility"},
        {@"sessionmanager", "createPlatformSessionManager"},
    };
    NSMutableArray<NSString*>* disabled = [NSMutableArray array];
    for (const auto& probe : probes) {
        if (!DataContainsASCII(qtGui, probe.second)) [disabled addObject:probe.first];
    }
    return disabled;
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
        if (PathIdentifiesQCocoa(url.path)) [result addObject:url];
    }
    return result;
}

static NSURL* PackagedFacadeRoot(void) {
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSURL* resources = NSBundle.mainBundle.resourceURL;
    if (resources == nil) return nil;

    NSURL* direct = [resources URLByAppendingPathComponent:@"MosaicQtQPA" isDirectory:YES];
    if ([fileManager fileExistsAtPath:direct.path]) return direct;

    // Compatibility lookup if a host build still used a macOS-style Resources/
    // folder. iOS resourceURL is the .app root, so this is App.app/Resources/.
    NSURL* nested = [[resources URLByAppendingPathComponent:@"Resources" isDirectory:YES]
                     URLByAppendingPathComponent:@"MosaicQtQPA" isDirectory:YES];
    if ([fileManager fileExistsAtPath:nested.path]) return nested;
    return direct;
}

static NSURL* PackagedFacadeForFamily(NSString* family) {
    if (family.length == 0) return nil;
    NSURL* root = PackagedFacadeRoot();
    if (root == nil) return nil;
    return [[[root URLByAppendingPathComponent:family isDirectory:YES]
             URLByAppendingPathComponent:@"platforms" isDirectory:YES]
            URLByAppendingPathComponent:@"libqmosaic.dylib" isDirectory:NO];
}

static std::vector<std::string> PackagedFamilies(void) {
    std::vector<std::string> families;
    for (NSString* family in @[@"6.5", @"6.6", @"6.7", @"6.8", @"6.9", @"6.10", @"6.11"]) {
        NSURL* facade = PackagedFacadeForFamily(family);
        if (facade != nil && [NSFileManager.defaultManager fileExistsAtPath:facade.path])
            families.emplace_back(family.UTF8String);
    }
    return families;
}

static NSData* FacadeBytesForPlan(const mosaic::compatibility::QtPlatformBackendPlan& plan) {
    if (!plan.ready()) return nil;
    NSString* family = [NSString stringWithUTF8String:plan.family.c_str()];
    NSURL* facade = PackagedFacadeForFamily(family);
    NSData* bytes = facade != nil
        ? [NSData dataWithContentsOfURL:facade options:NSDataReadingMappedIfSafe error:nil]
        : nil;
    return bytes != nil ? ARM64Slice(bytes) : nil;
}

static BOOL CopyFacade(NSURL* facade, NSURL* destination, NSError** error) {
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSData* facadeBytes = [NSData dataWithContentsOfURL:facade options:NSDataReadingMappedIfSafe error:error];
    if (facadeBytes == nil) return NO;
    if (ARM64Slice(facadeBytes) == nil) {
        if (error != nullptr)
            *error = StagingError(4, @"Packaged Mosaic Qt QPA facade has no arm64 Mach-O slice.");
        return NO;
    }

    NSDictionary* attributes = [fileManager attributesOfItemAtPath:destination.path error:nil];
    NSNumber* permissions = attributes[NSFilePosixPermissions] ?: @0755;
    NSURL* temporary = [[destination URLByDeletingLastPathComponent]
        URLByAppendingPathComponent:[NSString stringWithFormat:@".%@.%@.tmp",
            destination.lastPathComponent, NSUUID.UUID.UUIDString]];
    if (![facadeBytes writeToURL:temporary options:NSDataWritingAtomic error:error]) return NO;
    [fileManager setAttributes:@{NSFilePosixPermissions: permissions}
                  ofItemAtPath:temporary.path error:nil];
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

NSData* MOSAICQtQPAReplacementForGuestDylib(NSData* guestDylib,
                                             NSString* guestPath,
                                             NSURL* guestBundleURL,
                                             NSString** diagnostic) {
    if (guestDylib == nil) return nil;
    const char* disabled = std::getenv("MOSAIC_QT_QPA_DISABLE");
    if (disabled != nullptr && (std::strcmp(disabled, "1") == 0 ||
                                strcasecmp(disabled, "true") == 0)) {
        if (diagnostic != nullptr) *diagnostic = nil;
        return nil;
    }

    NSData* image = ARM64Slice(guestDylib);
    if (image == nil || (!PathIdentifiesQCocoa(guestPath) && !IsQCocoaMachO(image))) return nil;
    const auto version = QtCoreVersionFromMachO(image);
    if (!version.has_value() || mosaic::compatibility::qtQpaFamily(*version).empty()) {
        if (diagnostic != nullptr) *diagnostic = @"qcocoa Qt ABI family could not be proven or is unsupported";
        return nil;
    }
    NSArray<NSString*>* features = DetectDisabledQPAFeatures(guestBundleURL);
    if (features == nil) {
        if (diagnostic != nullptr) *diagnostic = @"guest QtGui QPA feature fingerprint could not be proven";
        return nil;
    }
    NSString* versionText = [NSString stringWithFormat:@"%u.%u.%u",
        version->major, version->minor, version->patch];
    NSError* resolutionError = nil;
    NSData* facade = MOSAICResolveQtQPA(versionText, features, diagnostic, &resolutionError);
    if (facade == nil && diagnostic != nullptr)
        *diagnostic = resolutionError.localizedDescription ?: @"matching Mosaic QPA is unavailable";
    return facade;
}

NSData* MOSAICQtQPAReplacementForGuestBundle(NSURL* guestBundleURL,
                                              NSString** diagnostic) {
    if (guestBundleURL == nil) return nil;
    const auto version = DetectGuestQtVersion(guestBundleURL);
    NSArray<NSString*>* features = DetectDisabledQPAFeatures(guestBundleURL);
    if (!version.has_value()) {
        if (diagnostic != nullptr) *diagnostic = @"guest Qt version could not be proven from QtCore/qcocoa";
        return nil;
    }
    if (features == nil) {
        if (diagnostic != nullptr) *diagnostic = @"guest QtGui feature fingerprint could not be proven";
        return nil;
    }
    if (mosaic::compatibility::qtQpaFamily(*version).empty()) {
        if (diagnostic != nullptr) *diagnostic = @"guest Qt version has no supported Mosaic QPA ABI family";
        return nil;
    }
    NSString* versionText = [NSString stringWithFormat:@"%u.%u.%u",
        version->major, version->minor, version->patch];
    NSError* resolutionError = nil;
    NSData* facade = MOSAICResolveQtQPA(versionText, features, diagnostic, &resolutionError);
    if (facade == nil && diagnostic != nullptr)
        *diagnostic = resolutionError.localizedDescription ?: @"matching Mosaic QPA is unavailable";
    return facade;
}

NSString* MOSAICQtQPACompatibilityIdentityForGuestBundle(NSURL* guestBundleURL,
                                                               NSString** diagnostic) {
    if (guestBundleURL == nil || CocoaPlatformPlugins(guestBundleURL).count == 0) {
        if (diagnostic != nullptr) *diagnostic = @"guest has no Cocoa QPA plugin";
        return @"qpa:none";
    }

    NSString* resolutionDiagnostic = nil;
    NSData* facade = MOSAICQtQPAReplacementForGuestBundle(guestBundleURL, &resolutionDiagnostic);
    if (facade == nil) {
        if (diagnostic != nullptr)
            *diagnostic = resolutionDiagnostic ?: @"compatible Qt QPA could not be resolved";
        return nil;
    }
    const auto version = DetectGuestQtVersion(guestBundleURL);
    NSArray<NSString*>* disabled = DetectDisabledQPAFeatures(guestBundleURL);
    NSString* profile = disabled.count == 0
        ? @"standard"
        : (disabled.count == 1
            ? [NSString stringWithFormat:@"%@-off", disabled.firstObject]
            : [@"off-" stringByAppendingString:[disabled componentsJoinedByString:@"-"]]);
    NSString* versionText = version.has_value()
        ? [NSString stringWithFormat:@"%u.%u.%u", version->major, version->minor, version->patch]
        : @"unknown";
    NSString* identity = [NSString stringWithFormat:@"qpa:%@:%@:%@",
        versionText, profile, SHA256Hex(facade)];
    if (diagnostic != nullptr) *diagnostic = resolutionDiagnostic;
    return identity;
}

BOOL MOSAICStageQtPlatformBackend(NSURL* guestBundleURL,
                                  void (^outputHandler)(NSString*),
                                  NSError** error) {
    if (guestBundleURL == nil) return YES;
    const char* disabled = std::getenv("MOSAIC_QT_QPA_DISABLE");
    if (disabled != nullptr && (std::strcmp(disabled, "1") == 0 ||
                                strcasecmp(disabled, "true") == 0)) {
        if (outputHandler != nil)
            outputHandler(@"[MosaicQtQPA] native QPA disabled by process policy");
        return YES;
    }

    NSArray<NSURL*>* cocoaPlugins = CocoaPlatformPlugins(guestBundleURL);
    if (cocoaPlugins.count == 0) return YES;

    const auto version = DetectGuestQtVersion(guestBundleURL);
    if (!version.has_value()) {
        return FailStagingClosed(outputHandler, error, 6,
            @"[MosaicQtQPA] qcocoa found but QtCore version could not be proven",
            @"Qt Cocoa cannot start because the guest QtCore version could not be proven.");
    }

    const auto plan = mosaic::compatibility::planQtPlatformBackend(*version, PackagedFamilies());
    NSString* versionText = [NSString stringWithFormat:@"%u.%u.%u",
        version->major, version->minor, version->patch];
    NSString* family = [NSString stringWithUTF8String:plan.family.c_str()];
    if (!plan.supportedFamily) {
        return FailStagingClosed(outputHandler, error, 7,
            [NSString stringWithFormat:@"[MosaicQtQPA] Qt %@ has no explicit QPA ABI family", versionText],
            [NSString stringWithFormat:
                @"Qt Cocoa cannot start: Qt %@ has no explicit Mosaic QPA ABI family.", versionText]);
    }
    if (!plan.packagedFacadeAvailable) {
        return FailStagingClosed(outputHandler, error, 8,
            [NSString stringWithFormat:
                @"[MosaicQtQPA] Qt %@ detected but facade %@ is not packaged", versionText, family],
            [NSString stringWithFormat:
                @"Qt Cocoa cannot start without the exact-minor Mosaic QPA facade: Qt %@ requires family %@.",
                versionText, family]);
    }

    NSURL* facade = PackagedFacadeForFamily(family);
    if (facade == nil || ![NSFileManager.defaultManager fileExistsAtPath:facade.path]) {
        return FailStagingClosed(outputHandler, error, 8,
            [NSString stringWithFormat:
                @"[MosaicQtQPA] Qt %@ detected but facade %@ is not packaged", versionText, family],
            [NSString stringWithFormat:
                @"Qt Cocoa cannot start without the exact-minor Mosaic QPA facade: Qt %@ requires family %@.",
                versionText, family]);
    }
    for (NSURL* plugin in cocoaPlugins) {
        NSError* copyError = nil;
        if (!CopyFacade(facade, plugin, &copyError)) {
            if (error != nullptr)
                *error = copyError ?: StagingError(5, @"Unable to stage Mosaic Qt QPA facade.");
            return NO;
        }
    }

    if (outputHandler != nil) {
        outputHandler([NSString stringWithFormat:
            @"[MosaicQtQPA] Qt %@ -> native Mosaic QPA %@", versionText, family]);
    }
    return YES;
}
