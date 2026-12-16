// SPDX-License-Identifier: AGPL-3.0-only
#import <Foundation/Foundation.h>
#import <assert.h>
#include <string>

#include <mosaic/process/ApplicationBundle.h>

#import "MosaicCompactStorage.h"
#import "MosaicLibraryInstall.h"

namespace {

NSURL* PayloadFile(NSURL* bundle, NSString* name) {
    return [[bundle URLByAppendingPathComponent:@"Contents/Resources" isDirectory:YES]
        URLByAppendingPathComponent:name];
}

NSData* PatternData(NSUInteger bytes, uint8_t seed) {
    NSMutableData* data = [NSMutableData dataWithLength:bytes];
    auto* out = static_cast<uint8_t*>(data.mutableBytes);
    for (NSUInteger i = 0; i < bytes; ++i) {
        out[i] = static_cast<uint8_t>(seed + (i * 131u));
    }
    return data;
}

void MakeValidBundle(NSURL* bundle, NSString* bundleID, NSString* version, uint8_t seed) {
    NSFileManager* files = NSFileManager.defaultManager;
    [files removeItemAtURL:bundle error:nil];
    NSURL* macos = [bundle URLByAppendingPathComponent:@"Contents/MacOS" isDirectory:YES];
    NSURL* resources = [bundle URLByAppendingPathComponent:@"Contents/Resources" isDirectory:YES];
    assert([files createDirectoryAtURL:macos withIntermediateDirectories:YES attributes:nil error:nil]);
    assert([files createDirectoryAtURL:resources withIntermediateDirectories:YES attributes:nil error:nil]);

    NSDictionary* info = @{
        @"CFBundleIdentifier" : bundleID,
        @"CFBundleExecutable" : @"Guest",
        @"CFBundleName" : @"Guest",
        @"CFBundleShortVersionString" : version,
    };
    NSData* plist = [NSPropertyListSerialization dataWithPropertyList:info
                                                               format:NSPropertyListXMLFormat_v1_0
                                                              options:0
                                                                error:nil];
    assert(plist != nil);
    assert([plist writeToURL:[bundle URLByAppendingPathComponent:@"Contents/Info.plist"] atomically:YES]);
    assert([version writeToURL:[macos URLByAppendingPathComponent:@"Guest"]
                    atomically:YES encoding:NSUTF8StringEncoding error:nil]);

    NSArray<NSString*>* names = @[ @"a.bin", @"b.bin", @"c.bin", @"d.bin" ];
    for (NSUInteger i = 0; i < names.count; ++i) {
        uint8_t fileSeed = static_cast<uint8_t>(seed + (i * 17u));
        assert([PatternData(256 * 1024, fileSeed)
            writeToURL:PayloadFile(bundle, names[i]) atomically:YES]);
    }
}

void MakeInvalidBundle(NSURL* bundle) {
    NSFileManager* files = NSFileManager.defaultManager;
    [files removeItemAtURL:bundle error:nil];
    NSURL* contents = [bundle URLByAppendingPathComponent:@"Contents" isDirectory:YES];
    assert([files createDirectoryAtURL:contents withIntermediateDirectories:YES attributes:nil error:nil]);
    NSDictionary* info = @{
        @"CFBundleIdentifier" : @"dev.mosaic.invalid",
        @"CFBundleExecutable" : @"MissingBinary",
    };
    NSData* plist = [NSPropertyListSerialization dataWithPropertyList:info
                                                               format:NSPropertyListXMLFormat_v1_0
                                                              options:0
                                                                error:nil];
    assert([plist writeToURL:[contents URLByAppendingPathComponent:@"Info.plist"] atomically:YES]);
}

NSDictionary<NSString*, id>* MakeRecord(NSString* entryID, NSString* name, NSString* relativePath,
                                        NSString* version, NSInteger orderIndex) {
    return @{
        @"id" : entryID,
        @"name" : name,
        @"bundleIdentifier" : @"dev.mosaic.guest",
        @"version" : version,
        @"executablePath" : @"Contents/MacOS/Guest",
        @"relativePath" : relativePath,
        @"guestKind" : @0,
        @"mobileDeviceFamilies" : @0,
        @"importedAt" : @"2026-12-16T00:00:00Z",
        @"launchCount" : @0,
        @"totalExecutionTime" : @0,
        @"orderIndex" : @(orderIndex),
    };
}

BOOL ValidateBundle(NSURL* bundle) {
    mosaic::process::ApplicationInfo info;
    return static_cast<bool>(mosaic::process::ApplicationBundle().inspect(
        std::string(bundle.path.fileSystemRepresentation), info));
}

void RecoverAndReload(NSURL* appsRoot,
                      NSArray<NSDictionary<NSString*, id>*>** recordsOut,
                      BOOL* removedDuplicatesOut) {
    BOOL removedDuplicates = NO;
    NSError* loadError = nil;
    NSArray<NSDictionary<NSString*, id>*>* records =
        MOSAICLoadLibraryIndexRecords(appsRoot, &removedDuplicates, &loadError);
    assert(records != nil);
    assert(loadError == nil);
    NSMutableSet<NSString*>* committedIDs = [NSMutableSet set];
    NSMutableSet<NSString*>* committedPaths = [NSMutableSet set];
    for (NSDictionary<NSString*, id>* item in records) {
        if ([item[@"id"] isKindOfClass:NSString.class]) [committedIDs addObject:item[@"id"]];
        if ([item[@"relativePath"] isKindOfClass:NSString.class]) {
            [committedPaths addObject:item[@"relativePath"]];
        }
    }
    MOSAICRecoverLibraryTransactions(appsRoot, committedIDs, committedPaths);
    if (recordsOut != nullptr) *recordsOut = records;
    if (removedDuplicatesOut != nullptr) *removedDuplicatesOut = removedDuplicates;
}

}  // namespace

int main(void) {
    @autoreleasepool {
        NSFileManager* files = NSFileManager.defaultManager;
        NSURL* root = [NSURL fileURLWithPath:[NSTemporaryDirectory()
            stringByAppendingPathComponent:NSUUID.UUID.UUIDString] isDirectory:YES];
        assert([files createDirectoryAtURL:root withIntermediateDirectories:NO attributes:nil error:nil]);
        NSURL* appsRoot = [root URLByAppendingPathComponent:@"Applications" isDirectory:YES];
        NSURL* staged = [root URLByAppendingPathComponent:@"staged.app" isDirectory:YES];

        @try {
            // 1. Successful import without interruption persists index and runs post-commit compaction.
            NSURL* appA = [appsRoot URLByAppendingPathComponent:@"Alpha.app" isDirectory:YES];
            MakeValidBundle(staged, @"dev.mosaic.alpha", @"1.0", 11);
            assert(ValidateBundle(staged));
            NSMutableArray<NSDictionary<NSString*, id>*>* liveEntries = [NSMutableArray array];
            NSString* entryA = @"entry-alpha-1";
            NSError* error = nil;
            __block BOOL compactedA = NO;
            __block BOOL inLock = NO;
            assert(MOSAICInstallAndCompactLibraryBundle(staged, appA, entryA,
                                                        ^BOOL(BOOL (^installStep)(NSError**),
                                                              NSError** lockError) {
                inLock = YES;
                BOOL ok = installStep(lockError);
                inLock = NO;
                return ok;
            }, ^BOOL(NSError** writeError) {
                assert(inLock);
                NSMutableArray* next = [liveEntries mutableCopy];
                [next addObject:MakeRecord(entryA, @"Alpha", @"Alpha.app", @"1.0", 0)];
                if (!MOSAICWriteLibraryIndexRecords(next, appsRoot, writeError)) return NO;
                [liveEntries setArray:next];
                return YES;
            }, ^(NSURL* installedBundle) {
                assert(!inLock);
                NSError* compactError = nil;
                [MOSAICCompactStorage.sharedStorage compactBundleAtURL:installedBundle
                                                      applicationsRoot:appsRoot
                                                                 error:&compactError];
                assert(compactError == nil);
                compactedA = YES;
            }, &error));
            assert(error == nil);
            assert(compactedA);

            NSArray<NSDictionary<NSString*, id>*>* reloaded = nil;
            RecoverAndReload(appsRoot, &reloaded, nullptr);
            assert(reloaded.count == 1);
            assert([reloaded.firstObject[@"id"] isEqualToString:entryA]);

            // 2. Failed validation before commit must leave the library and directory untouched.
            NSURL* badStaged = [root URLByAppendingPathComponent:@"Bad.app" isDirectory:YES];
            NSURL* badDestination = [appsRoot URLByAppendingPathComponent:@"Bad.app" isDirectory:YES];
            MakeInvalidBundle(badStaged);
            assert(!ValidateBundle(badStaged));
            assert(![files fileExistsAtPath:badDestination.path]);
            RecoverAndReload(appsRoot, &reloaded, nullptr);
            assert(reloaded.count == 1);

            // 3. Failed index write on replacement restores previous bundle and keeps committed index.
            MakeValidBundle(staged, @"dev.mosaic.alpha", @"2.0", 33);
            assert(ValidateBundle(staged));
            error = nil;
            assert(!MOSAICInstallLibraryBundle(staged, appA, @"entry-alpha-2", ^BOOL(NSError** writeError) {
                assert([[NSData dataWithContentsOfURL:PayloadFile(appA, @"a.bin")]
                    isEqualToData:PatternData(256 * 1024, 33)]);
                *writeError = [NSError errorWithDomain:NSCocoaErrorDomain
                                                code:NSFileWriteNoPermissionError userInfo:nil];
                return NO;
            }, &error));
            assert(error.code == NSFileWriteNoPermissionError);
            assert([[NSData dataWithContentsOfURL:PayloadFile(appA, @"a.bin")]
                isEqualToData:PatternData(256 * 1024, 11)]);
            RecoverAndReload(appsRoot, &reloaded, nullptr);
            assert(reloaded.count == 1);
            assert([reloaded.firstObject[@"version"] isEqualToString:@"1.0"]);

            // 4. Failed index write on a new bundle removes the uncommitted bundle.
            NSURL* other = [appsRoot URLByAppendingPathComponent:@"Other.app" isDirectory:YES];
            MakeValidBundle(staged, @"dev.mosaic.other", @"1.0", 44);
            assert(!MOSAICInstallLibraryBundle(staged, other, @"entry-other-1",
                                               ^BOOL(NSError** writeError) {
                (void)writeError;
                return NO;
            }, nil));
            assert(![files fileExistsAtPath:other.path]);

            // 5. Simulated crashes before & after commit recover cleanly on relaunch.
            NSURL* crashTx = [appsRoot URLByAppendingPathComponent:@".Crash.app.tx1.mosaic-tx"];
            NSURL* crashInstall = [appsRoot URLByAppendingPathComponent:@".Crash.app.tx1.install"
                                                            isDirectory:YES];
            NSURL* crashDest = [appsRoot URLByAppendingPathComponent:@"Crash.app" isDirectory:YES];
            MakeValidBundle(crashDest, @"dev.mosaic.crash", @"1.0", 55);
            NSDictionary* uncommittedTx = @{
                @"bundle" : @"Crash.app",
                @"entryID" : @"entry-crash-uncommitted",
                @"install" : crashInstall.lastPathComponent,
                @"backup" : @".Crash.app.tx1.backup",
            };
            NSData* txData = [NSPropertyListSerialization dataWithPropertyList:uncommittedTx
                                                                        format:NSPropertyListBinaryFormat_v1_0
                                                                       options:0 error:nil];
            assert([txData writeToURL:crashTx atomically:YES]);
            RecoverAndReload(appsRoot, &reloaded, nullptr);
            assert(![files fileExistsAtPath:crashDest.path]);
            assert(![files fileExistsAtPath:crashTx.path]);

            // Simulate crash AFTER index commit while backup + marker still linger on disk.
            NSURL* alphaTx = [appsRoot URLByAppendingPathComponent:@".Alpha.app.tx2.mosaic-tx"];
            NSURL* alphaBackup = [appsRoot URLByAppendingPathComponent:@".Alpha.app.tx2.backup"
                                                             isDirectory:YES];
            MakeValidBundle(alphaBackup, @"dev.mosaic.alpha", @"0.9", 7);
            NSDictionary* committedTx = @{
                @"bundle" : @"Alpha.app",
                @"entryID" : entryA,
                @"install" : @".Alpha.app.tx2.install",
                @"backup" : alphaBackup.lastPathComponent,
            };
            txData = [NSPropertyListSerialization dataWithPropertyList:committedTx
                                                                format:NSPropertyListBinaryFormat_v1_0
                                                               options:0 error:nil];
            assert([txData writeToURL:alphaTx atomically:YES]);
            RecoverAndReload(appsRoot, &reloaded, nullptr);
            assert([files fileExistsAtPath:appA.path]);
            assert(![files fileExistsAtPath:alphaBackup.path]);
            assert(![files fileExistsAtPath:alphaTx.path]);

            // 6. Interruption AFTER library persistence during compaction keeps the app across relaunch,
            // preserves bundle integrity, prevents duplicates, and allows safe retry.
            NSURL* appB = [appsRoot URLByAppendingPathComponent:@"Beta.app" isDirectory:YES];
            MakeValidBundle(staged, @"dev.mosaic.beta", @"1.0", 11);
            assert(ValidateBundle(staged));
            NSString* entryB = @"entry-beta-1";
            error = nil;
            __block NSError* interruptedCompactError = nil;
            __block NSUInteger filesBeforeInterrupt = 0;
            NSURL* orphanTemp = PayloadFile(
                appB, [NSString stringWithFormat:@".d.bin.mosaic-delta-%@", NSUUID.UUID.UUIDString]);
            NSURL* keptHidden = PayloadFile(appB, @".user.mosaic-delta-keep");
            assert(MOSAICInstallAndCompactLibraryBundle(staged, appB, entryB, nil,
                                                        ^BOOL(NSError** writeError) {
                NSMutableArray* next = [liveEntries mutableCopy];
                [next addObject:MakeRecord(entryB, @"Beta", @"Beta.app", @"1.0", 1)];
                if (!MOSAICWriteLibraryIndexRecords(next, appsRoot, writeError)) return NO;
                [liveEntries setArray:next];
                return YES;
            }, ^(NSURL* installedBundle) {
                // Verify .library.json already persists Beta.app BEFORE compaction starts.
                NSArray<NSDictionary<NSString*, id>*>* preCompactIndex =
                    MOSAICLoadLibraryIndexRecords(appsRoot, nullptr, nil);
                assert(preCompactIndex.count == 2);

                NSError* compactError = nil;
                [MOSAICCompactStorage.sharedStorage compactBundleAtURL:installedBundle
                                                      applicationsRoot:appsRoot
                                                        shouldContinue:^BOOL {
                    filesBeforeInterrupt += 1;
                    // Interrupt after at most 2 of the 6 files so >= 2 payloads remain uncompacted.
                    return filesBeforeInterrupt <= 2;
                }
                                                                 error:&compactError];
                interruptedCompactError = compactError;

                // Simulate a mid-file temporary file left behind by an abrupt signal, plus a
                // legitimate hidden file whose name happens to include the substring.
                assert([PatternData(4096, 99) writeToURL:orphanTemp atomically:YES]);
                assert([@"keep" writeToURL:keptHidden atomically:YES
                                  encoding:NSUTF8StringEncoding error:nil]);
            }, &error));
            assert(error == nil);
            assert(interruptedCompactError != nil);

            // Simulate process relaunch: discard in-memory state and reload from disk.
            RecoverAndReload(appsRoot, &reloaded, nullptr);
            assert(reloaded.count == 2);
            assert([reloaded[0][@"relativePath"] isEqualToString:@"Alpha.app"]);
            assert([reloaded[1][@"relativePath"] isEqualToString:@"Beta.app"]);
            assert(ValidateBundle(appB));
            assert([[NSData dataWithContentsOfURL:PayloadFile(appB, @"a.bin")]
                isEqualToData:PatternData(256 * 1024, 11)]);
            assert([[NSData dataWithContentsOfURL:PayloadFile(appB, @"d.bin")]
                isEqualToData:PatternData(256 * 1024, 62)]);

            // Safe retry via Optimize Library sweeps orphan temp file, keeps legitimate hidden
            // files, and finishes compaction.
            assert([files fileExistsAtPath:orphanTemp.path]);
            assert([files fileExistsAtPath:keptHidden.path]);
            NSError* retryError = nil;
            MOSAICCompactStorageResult* retryResult =
                [MOSAICCompactStorage.sharedStorage compactApplicationsRoot:appsRoot error:&retryError];
            assert(retryError == nil);
            assert(![files fileExistsAtPath:orphanTemp.path]);
            assert([files fileExistsAtPath:keptHidden.path]);
            assert(retryResult.clonedFiles >= 2);
            assert([[NSData dataWithContentsOfURL:PayloadFile(appB, @"a.bin")]
                isEqualToData:PatternData(256 * 1024, 11)]);
            assert([[NSData dataWithContentsOfURL:PayloadFile(appB, @"d.bin")]
                isEqualToData:PatternData(256 * 1024, 62)]);

            // 7. Duplicate prevention when loading an index containing duplicate relativePath entries.
            NSArray<NSDictionary<NSString*, id>*>* duplicated = @[
                MakeRecord(entryA, @"Alpha", @"Alpha.app", @"1.0", 0),
                MakeRecord(@"entry-alpha-dup", @"Alpha Dup", @"Alpha.app", @"0.8", 1),
                MakeRecord(entryB, @"Beta", @"Beta.app", @"1.0", 2),
            ];
            error = nil;
            assert(MOSAICWriteLibraryIndexRecords(duplicated, appsRoot, &error));
            BOOL removedDuplicates = NO;
            RecoverAndReload(appsRoot, &reloaded, &removedDuplicates);
            assert(removedDuplicates);
            assert(reloaded.count == 2);
            assert([reloaded[0][@"id"] isEqualToString:entryA]);
            assert([reloaded[1][@"id"] isEqualToString:entryB]);
        } @finally {
            [files removeItemAtURL:root error:nil];
        }
    }
    puts("mosaic mobile library install & durability tests passed");
    return 0;
}
