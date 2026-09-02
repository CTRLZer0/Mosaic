/*
 * Mosaic — mobile Device Lab diagnostics bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: read-only collection of application, AOT, runner and active support
 * pack state for the cross-device laboratory.
 * Changelog:
 * - 2026-08-30: initial runtime-backed Device Lab health collector.
 */
#import "MosaicDeviceLabBridge.h"

#import "MosaicLibrary.h"
#import "MosaicRunnerSlotCoordinator.h"
#import "MosaicRuntimeUpdateService.h"

#include <filesystem>

#include <mosaic/aot/AOTHealth.h>
#include <mosaic/compatibility/SupportPack.h>

NS_ASSUME_NONNULL_BEGIN

namespace {

NSString* StringFromStd(const std::string& value) {
    return [NSString stringWithUTF8String:value.c_str()] ?: @"";
}

NSDictionary<NSString*, id>* AOTRecordForEntry(MOSAICLibraryEntry* entry) {
    NSURL* bundleURL = entry.bundleURL;
    if (bundleURL == nil) {
        return @{
            @"applicationName" : entry.name ?: @"Unknown application",
            @"applicationIdentifier" : entry.bundleIdentifier ?: entry.entryID ?: @"unknown",
            @"imagePath" : @"",
            @"state" : @"unknown",
            @"formatVersion" : @0,
            @"imageBytes" : @0,
            @"guestImageBytes" : @0,
            @"segmentCount" : @0,
            @"codeSignatureBytes" : @0,
            @"temporaryArtifactCount" : @0,
            @"reason" : @"Application bundle URL is unavailable.",
        };
    }

    mosaic::aot::AOTHealthInspector inspector;
    mosaic::aot::AOTHealthReport report;
    const char* path = bundleURL.fileSystemRepresentation;
    const mosaic::core::Status status = inspector.inspectBundle(path != nullptr ? path : "", report);
    if (!status) {
        return @{
            @"applicationName" : entry.name ?: @"Unknown application",
            @"applicationIdentifier" : entry.bundleIdentifier ?: entry.entryID ?: @"unknown",
            @"imagePath" : @"",
            @"state" : @"unknown",
            @"formatVersion" : @0,
            @"imageBytes" : @0,
            @"guestImageBytes" : @0,
            @"segmentCount" : @0,
            @"codeSignatureBytes" : @0,
            @"temporaryArtifactCount" : @0,
            @"reason" : StringFromStd(status.message),
        };
    }

    return @{
        @"applicationName" : entry.name ?: @"Unknown application",
        @"applicationIdentifier" : entry.bundleIdentifier ?: entry.entryID ?: @"unknown",
        @"imagePath" : StringFromStd(report.imagePath),
        @"state" : [NSString stringWithUTF8String:mosaic::aot::aotHealthStateName(report.state)] ?: @"unknown",
        @"formatVersion" : @(report.header.version),
        @"imageBytes" : @(report.imageFileSize),
        @"guestImageBytes" : @(report.header.imageSize),
        @"segmentCount" : @(report.segmentCount),
        @"codeSignatureBytes" : @(report.header.codeSignatureSize),
        @"temporaryArtifactCount" : @(report.temporaryArtifactCount),
        @"reason" : StringFromStd(report.reason),
    };
}

NSArray<NSDictionary<NSString*, id>*>* PackDiagnostics(void) {
    NSURL* rootURL = MOSAICCompatibilityPackActivationRootURL();
    NSArray<NSURL*>* entries = [NSFileManager.defaultManager
        contentsOfDirectoryAtURL:rootURL
      includingPropertiesForKeys:@[ NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey ]
                         options:NSDirectoryEnumerationSkipsHiddenFiles
                           error:nil] ?: @[];

    NSMutableArray<NSDictionary<NSString*, id>*>* result = [NSMutableArray array];
    for (NSURL* url in entries) {
        if (![url.pathExtension.lowercaseString isEqualToString:@"mosaicpack"]) continue;
        NSNumber* regular = nil;
        NSNumber* symlink = nil;
        [url getResourceValue:&regular forKey:NSURLIsRegularFileKey error:nil];
        [url getResourceValue:&symlink forKey:NSURLIsSymbolicLinkKey error:nil];
        if (!regular.boolValue || symlink.boolValue) {
            [result addObject:@{ @"name" : url.lastPathComponent, @"valid" : @NO,
                                 @"reason" : @"Pack activation entry is not a regular file." }];
            continue;
        }
        mosaic::compatibility::SupportPack pack;
        mosaic::compatibility::SupportPackError error = mosaic::compatibility::SupportPackError::None;
        const std::filesystem::path path(url.fileSystemRepresentation ?: "");
        const BOOL valid = mosaic::compatibility::SupportPack::load(path, pack, &error);
        [result addObject:@{
            @"name" : url.lastPathComponent,
            @"valid" : @(valid),
            @"reason" : valid
                ? @""
                : ([NSString stringWithUTF8String:mosaic::compatibility::supportPackErrorName(error)] ?: @"invalid"),
        }];
    }
    [result sortUsingComparator:^NSComparisonResult(NSDictionary* lhs, NSDictionary* rhs) {
        return [lhs[@"name"] compare:rhs[@"name"] options:NSCaseInsensitiveSearch];
    }];
    return result;
}

}  // namespace

@implementation MOSAICDeviceLabBridge

+ (NSArray<NSDictionary<NSString*, id>*>*)aotInventory {
    NSArray<MOSAICLibraryEntry*>* apps = MOSAICLibraryManager.sharedManager.apps;
    NSMutableArray<NSDictionary<NSString*, id>*>* result =
        [NSMutableArray arrayWithCapacity:apps.count];
    for (MOSAICLibraryEntry* entry in apps) [result addObject:AOTRecordForEntry(entry)];
    return [result copy];
}

+ (NSArray<NSDictionary<NSString*, id>*>*)applicationInventory {
    NSArray<MOSAICLibraryEntry*>* apps = MOSAICLibraryManager.sharedManager.apps;
    NSMutableArray<NSDictionary<NSString*, id>*>* result =
        [NSMutableArray arrayWithCapacity:apps.count];
    for (MOSAICLibraryEntry* entry in apps) {
        NSURL* bundleURL = entry.bundleURL ?: [MOSAICLibraryManager.sharedManager bundleURLForEntry:entry];
        [result addObject:@{
            @"id" : entry.entryID ?: @"",
            @"name" : entry.name ?: @"Unknown application",
            @"bundleIdentifier" : entry.bundleIdentifier ?: @"",
            @"version" : entry.version ?: @"",
            @"bundlePath" : bundleURL.path ?: @"",
            @"launchCount" : @(MAX(0, entry.launchCount)),
            @"totalExecutionTime" : @(MAX(0.0, entry.totalExecutionTime)),
        }];
    }
    return [result copy];
}

+ (NSArray<NSString*>*)activeSupportPacks {
    NSMutableArray<NSString*>* result = [NSMutableArray array];
    for (NSDictionary<NSString*, id>* pack in PackDiagnostics()) {
        if ([pack[@"valid"] boolValue]) [result addObject:pack[@"name"] ?: @""];
    }
    return [result copy];
}

+ (NSDictionary<NSString*, id>*)runtimeState {
    NSArray<NSDictionary<NSString*, id>*>* slots =
        MOSAICRunnerSlotCoordinator.sharedCoordinator.diagnosticSnapshot;
    NSUInteger ready = 0;
    NSUInteger leased = 0;
    NSUInteger needsSanitization = 0;
    NSUInteger inaccessible = 0;
    for (NSDictionary<NSString*, id>* slot in slots) {
        NSString* state = slot[@"state"];
        if ([state isEqualToString:@"ready"]) ++ready;
        else if ([state isEqualToString:@"leased"]) ++leased;
        else if ([state isEqualToString:@"needsSanitization"]) ++needsSanitization;
        if (![slot[@"packagingAccessible"] boolValue]) ++inaccessible;
    }

    NSArray<NSDictionary<NSString*, id>*>* packs = PackDiagnostics();
    NSUInteger validPacks = 0;
    NSUInteger rejectedPacks = 0;
    for (NSDictionary<NSString*, id>* pack in packs) {
        if ([pack[@"valid"] boolValue]) ++validPacks;
        else ++rejectedPacks;
    }

    NSArray<NSDictionary<NSString*, id>*>* aot = self.aotInventory;
    NSUInteger aotReady = 0;
    NSUInteger aotUnhealthy = 0;
    unsigned long long aotBytes = 0;
    for (NSDictionary<NSString*, id>* record in aot) {
        if ([record[@"state"] isEqualToString:@"ready"]) ++aotReady;
        else ++aotUnhealthy;
        aotBytes += [record[@"imageBytes"] unsignedLongLongValue];
    }

    return @{
        @"runnerSlots" : slots,
        @"runnerSlotsTotal" : @(slots.count),
        @"runnerSlotsAvailable" : @(ready),
        @"activeSessions" : @(leased),
        @"runnerSlotsNeedsSanitization" : @(needsSanitization),
        @"runnerSlotsPackagingInaccessible" : @(inaccessible),
        @"strictRunnerIsolation" : @(MOSAICRunnerSlotCoordinator.sharedCoordinator.isStrictSlotPackagingAvailable),
        @"installedSupportPacks" : @(validPacks),
        @"rejectedSupportPacks" : @(rejectedPacks),
        @"packDiagnostics" : packs,
        @"aotImagesReady" : @(aotReady),
        @"aotImagesUnhealthy" : @(aotUnhealthy),
        @"aotCacheBytes" : @(aotBytes),
        @"applicationCount" : @(MOSAICLibraryManager.sharedManager.apps.count),
    };
}

@end

NS_ASSUME_NONNULL_END
