/*
 * Mosaic — Compact Storage device regression probe.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * This probe is inert unless MOSAIC_AUTOTEST_COMPACT_STORAGE is set. It uses
 * only NSTemporaryDirectory fixtures and writes a small result plist into the
 * host Documents container so device automation can verify APFS behavior.
 */
#import "MosaicCompactStorageDeviceProbe.h"

#import <Foundation/Foundation.h>

#include <copyfile.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <sys/clonefile.h>

#import "MosaicCompactStorage.h"
#import "../../../../../src/platform/ios/MosaicSharedVFSStorage.h"

namespace {
constexpr NSUInteger kProbePayloadBytes = 1024 * 1024;
constexpr NSUInteger kProbeDeltaOffset = 512 * 1024;
constexpr NSUInteger kProbeDeltaBytes = 16 * 1024;
constexpr uint64_t kMinimumExpectedDeltaSharing = 900 * 1024;

NSException* ProbeFailure(NSString* name, NSString* reason) {
    return [NSException exceptionWithName:name reason:reason userInfo:nil];
}

void WriteReport(NSDictionary* report, NSFileManager* fm) {
    NSURL* documents = [NSURL fileURLWithPath:[NSHomeDirectory()
        stringByAppendingPathComponent:@"Documents"] isDirectory:YES];
    [fm createDirectoryAtURL:documents withIntermediateDirectories:YES attributes:nil error:nil];
    [report writeToURL:[documents URLByAppendingPathComponent:@"compact-storage-device-probe.plist"]
             atomically:YES];
}
}  // namespace

void MOSAICRunCompactStorageDeviceProbeIfRequested(void) {
    const BOOL runFixtureProbe = getenv("MOSAIC_AUTOTEST_COMPACT_STORAGE") != nullptr;
    const BOOL runLiveProfile = getenv("MOSAIC_AUTOTEST_COMPACT_STORAGE_LIVE") != nullptr;
    if (!runFixtureProbe && !runLiveProfile) return;

    NSFileManager* fm = NSFileManager.defaultManager;
    if (runLiveProfile) {
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
            NSMutableDictionary* liveReport = [@{ @"schema": @1, @"mode": @"live" } mutableCopy];
            const char* liveRunID = getenv("MOSAIC_AUTOTEST_COMPACT_STORAGE_RUN_ID");
            if (liveRunID != nullptr && liveRunID[0] != '\0')
                liveReport[@"runID"] = [NSString stringWithUTF8String:liveRunID];
            NSError* layoutError = nil;
            if (!MOSAICEnsureSharedVFSLayout(&layoutError)) {
                liveReport[@"status"] = @"fail";
                liveReport[@"error"] = layoutError.localizedDescription ?: @"Unable to prepare shared VFS.";
                WriteReport(liveReport, fm);
                return;
            }
            NSURL* applicationsRoot = MOSAICSharedVFSApplicationsURL();
            NSError* error = nil;
            MOSAICCompactStorageStatistics* before =
                [MOSAICCompactStorage.sharedStorage statisticsForApplicationsRoot:applicationsRoot error:&error];
            CFAbsoluteTime started = CFAbsoluteTimeGetCurrent();
            MOSAICCompactStorageResult* result = error == nil
                ? [MOSAICCompactStorage.sharedStorage compactApplicationsRoot:applicationsRoot error:&error]
                : nil;
            const double seconds = CFAbsoluteTimeGetCurrent() - started;
            MOSAICCompactStorageStatistics* after = error == nil
                ? [MOSAICCompactStorage.sharedStorage statisticsForApplicationsRoot:applicationsRoot error:&error]
                : nil;
            if (error != nil || result == nil || after == nil) {
                liveReport[@"status"] = @"fail";
                liveReport[@"error"] = error.localizedDescription ?: @"Live compact-storage profile failed.";
            } else {
                liveReport[@"status"] = @"pass";
                liveReport[@"durationSeconds"] = @(seconds);
                liveReport[@"bundlesScanned"] = @(result.bundlesScanned);
                liveReport[@"filesScanned"] = @(result.filesScanned);
                liveReport[@"eligibleFiles"] = @(result.eligibleFiles);
                liveReport[@"logicalBytesScanned"] = @(result.logicalBytesScanned);
                liveReport[@"eligibleBytes"] = @(result.eligibleBytes);
                liveReport[@"fullHashBytes"] = @(result.fullHashBytes);
                liveReport[@"sampledBytes"] = @(result.sampledBytes);
                liveReport[@"clonedFiles"] = @(result.clonedFiles);
                liveReport[@"exactClonedFiles"] = @(result.exactClonedFiles);
                liveReport[@"deltaClonedFiles"] = @(result.deltaClonedFiles);
                liveReport[@"reusedCompactedFiles"] = @(result.reusedCompactedFiles);
                liveReport[@"newEstimatedSavedBytes"] = @(result.estimatedSavedBytes);
                liveReport[@"beforeEstimatedSavedBytes"] = @(before.estimatedSavedBytes);
                liveReport[@"afterEstimatedSavedBytes"] = @(after.estimatedSavedBytes);
                liveReport[@"afterExactSavedBytes"] = @(after.exactSavedBytes);
                liveReport[@"afterDeltaSavedBytes"] = @(after.deltaSavedBytes);
                liveReport[@"indexedFiles"] = @(after.indexedFiles);
            }
            WriteReport(liveReport, fm);
        });
        return;
    }
    NSURL* root = [NSURL fileURLWithPath:[NSTemporaryDirectory()
        stringByAppendingPathComponent:[@"MosaicCompactDeviceProbe-"
            stringByAppendingString:NSUUID.UUID.UUIDString]] isDirectory:YES];
    NSURL* apps = [root URLByAppendingPathComponent:@"Applications" isDirectory:YES];
    NSMutableDictionary* report = [@{ @"schema": @1 } mutableCopy];
    const char* runID = getenv("MOSAIC_AUTOTEST_COMPACT_STORAGE_RUN_ID");
    if (runID != nullptr && runID[0] != '\0')
        report[@"runID"] = [NSString stringWithUTF8String:runID];

    @try {
        NSMutableData* payload = [NSMutableData dataWithLength:kProbePayloadBytes];
        uint8_t* bytes = static_cast<uint8_t*>(payload.mutableBytes);
        for (NSUInteger i = 0; i < payload.length; ++i)
            bytes[i] = static_cast<uint8_t>(17u + (i * 131u));

        NSMutableArray<NSURL*>* bundles = [NSMutableArray array];
        for (NSString* name in @[@"DeviceA.app", @"DeviceB.app", @"DeviceC.app"]) {
            NSURL* bundle = [apps URLByAppendingPathComponent:name isDirectory:YES];
            [fm createDirectoryAtURL:bundle withIntermediateDirectories:YES attributes:nil error:nil];
            [bundles addObject:bundle];
        }
        NSURL* a = [bundles[0] URLByAppendingPathComponent:@"payload.bin"];
        NSURL* b = [bundles[1] URLByAppendingPathComponent:@"payload.bin"];
        NSURL* c = [bundles[2] URLByAppendingPathComponent:@"payload.bin"];
        if (![payload writeToURL:a options:NSDataWritingAtomic error:nil])
            @throw ProbeFailure(@"MosaicCompactProbeWrite", @"Unable to create exact seed fixture.");

        NSURL* directClone = [root URLByAppendingPathComponent:@"direct-clone.bin"];
        errno = 0;
        int cloneRC = clonefile(a.fileSystemRepresentation, directClone.fileSystemRepresentation,
                                CLONE_NOFOLLOW | CLONE_NOOWNERCOPY);
        report[@"directCloneRC"] = @(cloneRC);
        report[@"directCloneErrno"] = @(cloneRC == 0 ? 0 : errno);
        if (cloneRC == 0) [fm removeItemAtURL:directClone error:nil];

        NSURL* copyClone = [root URLByAppendingPathComponent:@"copyfile-clone.bin"];
        errno = 0;
        int copyCloneRC = copyfile(a.fileSystemRepresentation, copyClone.fileSystemRepresentation,
                                   nullptr, COPYFILE_ALL | COPYFILE_CLONE_FORCE | COPYFILE_NOFOLLOW);
        report[@"copyfileCloneRC"] = @(copyCloneRC);
        report[@"copyfileCloneErrno"] = @(copyCloneRC == 0 ? 0 : errno);
        if (copyCloneRC == 0) [fm removeItemAtURL:copyClone error:nil];

        NSError* error = nil;
        MOSAICCompactStorageResult* seed =
            [MOSAICCompactStorage.sharedStorage compactBundleAtURL:bundles[0]
                                                   applicationsRoot:apps error:&error];
        if (error != nil) @throw ProbeFailure(@"MosaicCompactProbeSeed", error.localizedDescription);
        report[@"seedCloneFailures"] = @(seed.cloneFailures);
        report[@"seedHashFailures"] = @(seed.hashFailures);
        report[@"seedExactClonedFiles"] = @(seed.exactClonedFiles);

        if (![payload writeToURL:b options:NSDataWritingAtomic error:nil])
            @throw ProbeFailure(@"MosaicCompactProbeWrite", @"Unable to create exact peer fixture.");
        MOSAICCompactStorageResult* exact =
            [MOSAICCompactStorage.sharedStorage compactBundleAtURL:bundles[1]
                                                   applicationsRoot:apps error:&error];
        report[@"exactClonedFilesObserved"] = @(exact.exactClonedFiles);
        report[@"exactCloneFailures"] = @(exact.cloneFailures);
        report[@"exactHashFailures"] = @(exact.hashFailures);
        report[@"exactEligibleFiles"] = @(exact.eligibleFiles);
        if (error != nil || exact.exactClonedFiles != 1)
            @throw ProbeFailure(@"MosaicCompactProbeExact",
                                error.localizedDescription ?: @"Exact clone not created.");

        NSMutableData* deltaPayload = [payload mutableCopy];
        memset(static_cast<uint8_t*>(deltaPayload.mutableBytes) + kProbeDeltaOffset,
               0xa5, kProbeDeltaBytes);
        if (![deltaPayload writeToURL:c options:NSDataWritingAtomic error:nil])
            @throw ProbeFailure(@"MosaicCompactProbeDeltaWrite", @"Unable to create delta fixture.");
        MOSAICCompactStorageResult* delta =
            [MOSAICCompactStorage.sharedStorage compactBundleAtURL:bundles[2]
                                                   applicationsRoot:apps error:&error];
        if (error != nil || delta.deltaClonedFiles != 1 ||
            delta.deltaSharedBytes < kMinimumExpectedDeltaSharing)
            @throw ProbeFailure(@"MosaicCompactProbeDelta",
                                error.localizedDescription ?: @"Delta clone not created.");

        NSFileHandle* writer = [NSFileHandle fileHandleForWritingToURL:b error:&error];
        if (writer == nil) @throw ProbeFailure(@"MosaicCompactProbeCoWOpen", error.localizedDescription);
        [writer seekToFileOffset:0];
        uint8_t changed = 0xee;
        [writer writeData:[NSData dataWithBytes:&changed length:1]];
        [writer synchronizeFile];
        [writer closeFile];
        NSData* sourceAfter = [NSData dataWithContentsOfURL:a options:NSDataReadingMappedIfSafe error:&error];
        const BOOL cowIsolated = sourceAfter.length == payload.length &&
            static_cast<const uint8_t*>(sourceAfter.bytes)[0] != changed;
        if (!cowIsolated)
            @throw ProbeFailure(@"MosaicCompactProbeCoW", @"CoW mutation leaked into source.");

        report[@"status"] = @"pass";
        report[@"exactClonedFiles"] = @(exact.exactClonedFiles);
        report[@"deltaClonedFiles"] = @(delta.deltaClonedFiles);
        report[@"deltaSharedBytes"] = @(delta.deltaSharedBytes);
        report[@"cowIsolated"] = @YES;
        NSLog(@"[MosaicCompactStorage] DEVICE_PROBE PASS exact=%lu delta=%lu shared=%llu",
              (unsigned long)exact.exactClonedFiles, (unsigned long)delta.deltaClonedFiles,
              (unsigned long long)delta.deltaSharedBytes);
    } @catch (NSException* exception) {
        report[@"status"] = @"fail";
        report[@"error"] = exception.reason ?: exception.name ?: @"Unknown probe failure.";
        NSLog(@"[MosaicCompactStorage] DEVICE_PROBE FAIL %@", report[@"error"]);
    } @finally {
        WriteReport(report, fm);
        [fm removeItemAtURL:root error:nil];
    }
}
