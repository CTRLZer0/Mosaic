#import <Foundation/Foundation.h>
#import <sys/stat.h>
#import <unistd.h>

#import "MosaicCompactStorage.h"

static BOOL WritePattern(NSURL* url, NSUInteger bytes, uint8_t seed) {
    NSMutableData* data = [NSMutableData dataWithLength:bytes];
    uint8_t* out = static_cast<uint8_t*>(data.mutableBytes);
    for (NSUInteger i = 0; i < bytes; ++i) out[i] = static_cast<uint8_t>(seed + (i * 131u));
    return [data writeToURL:url atomically:YES];
}

static int Fail(NSString* message) {
    fprintf(stderr, "%s\n", message.UTF8String ?: "compact storage test failure");
    return 1;
}

int main(void) {
    @autoreleasepool {
        NSFileManager* fm = NSFileManager.defaultManager;
        NSURL* root = [NSURL fileURLWithPath:[NSTemporaryDirectory()
            stringByAppendingPathComponent:[@"MosaicCompactHarness-" stringByAppendingString:NSUUID.UUID.UUIDString]]
                                     isDirectory:YES];
        NSURL* apps = [root URLByAppendingPathComponent:@"Applications" isDirectory:YES];
        NSURL* appA = [apps URLByAppendingPathComponent:@"Alpha.app" isDirectory:YES];
        NSURL* appB = [apps URLByAppendingPathComponent:@"Beta.app" isDirectory:YES];
        [fm createDirectoryAtURL:appA withIntermediateDirectories:YES attributes:nil error:nil];

        NSURL* alpha = [appA URLByAppendingPathComponent:@"payload.bin"];
        if (!WritePattern(alpha, 1024 * 1024, 17)) return Fail(@"unable to create first fixture payload");
        chmod(alpha.fileSystemRepresentation, 0755);
        NSURL* hardSeed = [appA URLByAppendingPathComponent:@"hardlink-seed.bin"];
        if (!WritePattern(hardSeed, 256 * 1024, 29)) return Fail(@"unable to create hard-link seed");

        MOSAICCompactStorage* storage = MOSAICCompactStorage.sharedStorage;
        NSError* error = nil;
        MOSAICCompactStorageResult* first = [storage compactBundleAtURL:appA applicationsRoot:apps error:&error];
        if (error != nil) return Fail([@"first compaction failed: " stringByAppendingString:error.description]);
        if (first.clonedFiles != 0) return Fail(@"first unique payload unexpectedly cloned");
        if (first.fullHashBytes != 0 || first.sampledBytes != 0)
            return Fail(@"unique first import performed unnecessary payload reads");

        [fm createDirectoryAtURL:appB withIntermediateDirectories:YES attributes:nil error:nil];
        NSURL* beta = [appB URLByAppendingPathComponent:@"payload.bin"];
        if (!WritePattern(beta, 1024 * 1024, 17)) return Fail(@"unable to create duplicate fixture payload");
        chmod(beta.fileSystemRepresentation, 0600);
        NSURL* outside = [root URLByAppendingPathComponent:@"outside.bin"];
        if (!WritePattern(outside, 8192, 9)) return Fail(@"unable to create outside fixture");
        NSURL* link = [appB URLByAppendingPathComponent:@"outside-link"];
        if (symlink(outside.fileSystemRepresentation, link.fileSystemRepresentation) != 0)
            return Fail(@"unable to create symlink fixture");
        NSURL* hardA = [appB URLByAppendingPathComponent:@"hard-a.bin"];
        NSURL* hardB = [appB URLByAppendingPathComponent:@"hard-b.bin"];
        if (!WritePattern(hardA, 256 * 1024, 29) ||
            ::link(hardA.fileSystemRepresentation, hardB.fileSystemRepresentation) != 0)
            return Fail(@"unable to create hard-link fixture");
        struct stat hardBefore{};
        if (lstat(hardA.fileSystemRepresentation, &hardBefore) != 0 || hardBefore.st_nlink < 2)
            return Fail(@"hard-link fixture did not share an inode");

        error = nil;
        MOSAICCompactStorageResult* second = [storage compactBundleAtURL:appB applicationsRoot:apps error:&error];
        if (error != nil) return Fail([@"second compaction failed: " stringByAppendingString:error.description]);
        if (second.clonedFiles != 1 || second.estimatedSavedBytes < 1024 * 1024)
            return Fail(@"duplicate payload was not APFS-cloned");

        struct stat betaStat{};
        if (lstat(beta.fileSystemRepresentation, &betaStat) != 0 || (betaStat.st_mode & 0777) != 0600)
            return Fail(@"destination metadata was not preserved");
        struct stat linkStat{};
        if (lstat(link.fileSystemRepresentation, &linkStat) != 0 || !S_ISLNK(linkStat.st_mode))
            return Fail(@"symlink was modified by compact storage");
        struct stat hardAAfter{};
        struct stat hardBAfter{};
        if (lstat(hardA.fileSystemRepresentation, &hardAAfter) != 0 ||
            lstat(hardB.fileSystemRepresentation, &hardBAfter) != 0 ||
            hardAAfter.st_ino != hardBAfter.st_ino || hardAAfter.st_ino != hardBefore.st_ino ||
            hardAAfter.st_nlink < 2 || hardBAfter.st_nlink < 2)
            return Fail(@"compact storage broke hard-link topology");

        int fd = open(beta.fileSystemRepresentation, O_WRONLY);
        if (fd < 0) return Fail(@"unable to open cloned destination for CoW check");
        const uint8_t changed = 0xee;
        if (pwrite(fd, &changed, 1, 0) != 1) { close(fd); return Fail(@"CoW write failed"); }
        close(fd);
        NSData* alphaData = [NSData dataWithContentsOfURL:alpha options:NSDataReadingMappedIfSafe error:nil];
        if (alphaData.length == 0 || static_cast<const uint8_t*>(alphaData.bytes)[0] == changed)
            return Fail(@"clone mutation leaked into the source file");

        // Exercise the replacement path used by MosaicLibrary: the previous
        // app version temporarily lives under a hidden backup name and must
        // remain usable as a clone source until the replacement is compacted.
        if (!WritePattern(beta, 1024 * 1024, 17)) return Fail(@"unable to restore update fixture");
        [storage forgetBundleAtURL:appA applicationsRoot:apps];
        [fm removeItemAtURL:appA error:nil];
        NSURL* backup = [apps URLByAppendingPathComponent:@".Beta.app.update-backup" isDirectory:YES];
        if (![fm moveItemAtURL:appB toURL:backup error:nil]) return Fail(@"unable to stage update backup");
        if (![storage indexBundleAtURL:backup applicationsRoot:apps error:&error])
            return Fail(@"unable to index transactional update backup");
        [fm createDirectoryAtURL:appB withIntermediateDirectories:YES attributes:nil error:nil];
        beta = [appB URLByAppendingPathComponent:@"payload.bin"];
        if (!WritePattern(beta, 1024 * 1024, 17)) return Fail(@"unable to create replacement payload");
        MOSAICCompactStorageResult* update = [storage compactBundleAtURL:appB applicationsRoot:apps error:&error];
        if (error != nil || update.clonedFiles != 1) return Fail(@"replacement did not reuse transactional backup");
        [storage forgetBundleAtURL:backup applicationsRoot:apps];
        [fm removeItemAtURL:backup error:nil];

        NSURL* appC = [apps URLByAppendingPathComponent:@"Gamma.app" isDirectory:YES];
        [fm createDirectoryAtURL:appC withIntermediateDirectories:YES attributes:nil error:nil];
        NSURL* gamma = [appC URLByAppendingPathComponent:@"payload.bin"];
        if (!WritePattern(gamma, 1024 * 1024, 17)) return Fail(@"unable to create delta fixture");
        int gammaFD = open(gamma.fileSystemRepresentation, O_WRONLY | O_CLOEXEC);
        if (gammaFD < 0) return Fail(@"unable to open delta fixture");
        uint8_t patch[16 * 1024];
        memset(patch, 0xa5, sizeof(patch));
        if (pwrite(gammaFD, patch, sizeof(patch), 512 * 1024) != sizeof(patch)) {
            close(gammaFD);
            return Fail(@"unable to patch delta fixture");
        }
        close(gammaFD);
        NSData* gammaBefore = [NSData dataWithContentsOfURL:gamma];
        MOSAICCompactStorageResult* delta = [storage compactBundleAtURL:appC applicationsRoot:apps error:&error];
        if (error != nil || delta.deltaClonedFiles != 1 || delta.exactClonedFiles != 0 ||
            delta.deltaSharedBytes < 900 * 1024) return Fail(@"similar payload did not delta-clone");
        NSData* gammaAfter = [NSData dataWithContentsOfURL:gamma];
        if (![gammaBefore isEqualToData:gammaAfter]) return Fail(@"delta clone changed file contents");

        NSURL* index = [[apps URLByAppendingPathComponent:@".mosaic-compact" isDirectory:YES]
            URLByAppendingPathComponent:@"index.plist"];
        if (![fm fileExistsAtPath:index.path]) return Fail(@"rebuildable compact index was not written");

        // Maintenance must compact apps that predate compact storage, then become
        // idempotent: a second pass reuses validated catalog records and does
        // not replace already-shared files again.
        NSURL* maintenanceApps = [root URLByAppendingPathComponent:@"MaintenanceApplications" isDirectory:YES];
        NSURL* oldA = [maintenanceApps URLByAppendingPathComponent:@"OldA.app" isDirectory:YES];
        NSURL* oldB = [maintenanceApps URLByAppendingPathComponent:@"OldB.app" isDirectory:YES];
        NSURL* oldC = [maintenanceApps URLByAppendingPathComponent:@"OldC.app" isDirectory:YES];
        for (NSURL* bundle in @[oldA, oldB, oldC])
            [fm createDirectoryAtURL:bundle withIntermediateDirectories:YES attributes:nil error:nil];
        NSURL* oldAPayload = [oldA URLByAppendingPathComponent:@"Contents/shared.bin"];
        NSURL* oldBPayload = [oldB URLByAppendingPathComponent:@"Contents/shared.bin"];
        NSURL* oldCPayload = [oldC URLByAppendingPathComponent:@"Contents/shared.bin"];
        for (NSURL* payload in @[oldAPayload, oldBPayload, oldCPayload])
            [fm createDirectoryAtURL:payload.URLByDeletingLastPathComponent
          withIntermediateDirectories:YES attributes:nil error:nil];
        if (!WritePattern(oldAPayload, 1024 * 1024, 47) ||
            !WritePattern(oldBPayload, 1024 * 1024, 47) ||
            !WritePattern(oldCPayload, 1024 * 1024, 47)) return Fail(@"unable to create maintenance fixtures");
        int oldCFD = open(oldCPayload.fileSystemRepresentation, O_WRONLY | O_CLOEXEC);
        if (oldCFD < 0) return Fail(@"unable to open maintenance delta fixture");
        memset(patch, 0x6d, sizeof(patch));
        if (pwrite(oldCFD, patch, sizeof(patch), 256 * 1024) != sizeof(patch)) {
            close(oldCFD);
            return Fail(@"unable to patch maintenance delta fixture");
        }
        close(oldCFD);

        error = nil;
        MOSAICCompactStorageResult* maintenance =
            [storage compactApplicationsRoot:maintenanceApps error:&error];
        if (error != nil || maintenance.bundlesScanned != 3 || maintenance.clonedFiles < 2 ||
            maintenance.estimatedSavedBytes < 1500 * 1024)
            return Fail(@"retroactive maintenance did not compact legacy apps");
        MOSAICCompactStorageStatistics* stats =
            [storage statisticsForApplicationsRoot:maintenanceApps error:&error];
        if (error != nil || stats.indexedFiles < 3 || stats.exactSharedFiles < 1 ||
            stats.deltaSharedFiles < 1 || stats.estimatedSavedBytes < 1500 * 1024 ||
            stats.lastMaintenanceAt == nil) return Fail(@"compact storage statistics are incomplete");

        struct stat beforeSecondPass{};
        if (lstat(oldBPayload.fileSystemRepresentation, &beforeSecondPass) != 0)
            return Fail(@"unable to stat maintenance payload before idempotence check");
        MOSAICCompactStorageResult* maintenanceAgain =
            [storage compactApplicationsRoot:maintenanceApps error:&error];
        struct stat afterSecondPass{};
        if (lstat(oldBPayload.fileSystemRepresentation, &afterSecondPass) != 0)
            return Fail(@"unable to stat maintenance payload after idempotence check");
        if (error != nil || maintenanceAgain.clonedFiles != 0 || maintenanceAgain.reusedCompactedFiles < 2 ||
            beforeSecondPass.st_ino != afterSecondPass.st_ino)
            return Fail(@"second maintenance pass rewrote already-compacted content");

        // Exact lineage accounting must not keep counting a deleted source as
        // physical savings when it was the only peer left in that clone group.
        [storage forgetBundleAtURL:oldA applicationsRoot:maintenanceApps];
        [fm removeItemAtURL:oldA error:nil];
        MOSAICCompactStorageStatistics* afterDelete =
            [storage statisticsForApplicationsRoot:maintenanceApps error:&error];
        if (error != nil || afterDelete.indexedFiles < 2)
            return Fail(@"statistics did not survive source deletion");

        // A pure delta pair has no exact-clone root. Its source must still be
        // remembered as a stable delta anchor so maintenance remains idempotent.
        NSURL* deltaOnlyApps = [root URLByAppendingPathComponent:@"DeltaOnlyApplications" isDirectory:YES];
        NSURL* deltaBase = [deltaOnlyApps URLByAppendingPathComponent:@"Base.app" isDirectory:YES];
        NSURL* deltaPeer = [deltaOnlyApps URLByAppendingPathComponent:@"Peer.app" isDirectory:YES];
        for (NSURL* bundle in @[deltaBase, deltaPeer])
            [fm createDirectoryAtURL:bundle withIntermediateDirectories:YES attributes:nil error:nil];
        NSURL* deltaBasePayload = [deltaBase URLByAppendingPathComponent:@"Contents/runtime.bin"];
        NSURL* deltaPeerPayload = [deltaPeer URLByAppendingPathComponent:@"Contents/runtime.bin"];
        for (NSURL* payload in @[deltaBasePayload, deltaPeerPayload])
            [fm createDirectoryAtURL:payload.URLByDeletingLastPathComponent
          withIntermediateDirectories:YES attributes:nil error:nil];
        if (!WritePattern(deltaBasePayload, 1024 * 1024, 83) ||
            !WritePattern(deltaPeerPayload, 1024 * 1024, 83)) return Fail(@"unable to create delta-only fixtures");
        int deltaPeerFD = open(deltaPeerPayload.fileSystemRepresentation, O_WRONLY | O_CLOEXEC);
        if (deltaPeerFD < 0) return Fail(@"unable to open delta-only peer");
        memset(patch, 0x39, sizeof(patch));
        if (pwrite(deltaPeerFD, patch, sizeof(patch), 384 * 1024) != sizeof(patch)) {
            close(deltaPeerFD); return Fail(@"unable to patch delta-only peer");
        }
        close(deltaPeerFD);
        MOSAICCompactStorageResult* deltaOnlyFirst =
            [storage compactApplicationsRoot:deltaOnlyApps error:&error];
        if (error != nil || deltaOnlyFirst.deltaClonedFiles != 1)
            return Fail(@"pure delta maintenance did not create one delta clone");
        struct stat deltaBaseBefore{};
        if (lstat(deltaBasePayload.fileSystemRepresentation, &deltaBaseBefore) != 0)
            return Fail(@"unable to stat pure delta base");
        MOSAICCompactStorageResult* deltaOnlySecond =
            [storage compactApplicationsRoot:deltaOnlyApps error:&error];
        struct stat deltaBaseAfter{};
        if (lstat(deltaBasePayload.fileSystemRepresentation, &deltaBaseAfter) != 0)
            return Fail(@"unable to restat pure delta base");
        if (error != nil || deltaOnlySecond.clonedFiles != 0 ||
            deltaOnlySecond.reusedCompactedFiles != 2 ||
            deltaBaseBefore.st_ino != deltaBaseAfter.st_ino) {
            fprintf(stderr, "delta second: cloned=%lu reused=%lu exact=%lu delta=%lu base_inode=%llu->%llu\n",
                    (unsigned long)deltaOnlySecond.clonedFiles,
                    (unsigned long)deltaOnlySecond.reusedCompactedFiles,
                    (unsigned long)deltaOnlySecond.exactClonedFiles,
                    (unsigned long)deltaOnlySecond.deltaClonedFiles,
                    (unsigned long long)deltaBaseBefore.st_ino,
                    (unsigned long long)deltaBaseAfter.st_ino);
            return Fail(@"pure delta maintenance was not idempotent");
        }

        // Relationship metadata must heal if an app disappears without going
        // through MosaicLibrary (filesystem restore, interrupted update, etc.).
        // A surviving singleton must become eligible for compaction again.
        NSURL* repairApps = [root URLByAppendingPathComponent:@"RepairApplications" isDirectory:YES];
        NSURL* exactSourceApp = [repairApps URLByAppendingPathComponent:@"ExactSource.app" isDirectory:YES];
        NSURL* exactPeerApp = [repairApps URLByAppendingPathComponent:@"ExactPeer.app" isDirectory:YES];
        [fm createDirectoryAtURL:exactSourceApp withIntermediateDirectories:YES attributes:nil error:nil];
        NSURL* exactSource = [exactSourceApp URLByAppendingPathComponent:@"Contents/exact.bin"];
        [fm createDirectoryAtURL:exactSource.URLByDeletingLastPathComponent
      withIntermediateDirectories:YES attributes:nil error:nil];
        if (!WritePattern(exactSource, 1024 * 1024, 101)) return Fail(@"unable to create exact repair source");
        [storage compactBundleAtURL:exactSourceApp applicationsRoot:repairApps error:&error];
        [fm createDirectoryAtURL:exactPeerApp withIntermediateDirectories:YES attributes:nil error:nil];
        NSURL* exactPeer = [exactPeerApp URLByAppendingPathComponent:@"Contents/exact.bin"];
        [fm createDirectoryAtURL:exactPeer.URLByDeletingLastPathComponent
      withIntermediateDirectories:YES attributes:nil error:nil];
        if (!WritePattern(exactPeer, 1024 * 1024, 101)) return Fail(@"unable to create exact repair peer");
        MOSAICCompactStorageResult* exactRepair =
            [storage compactBundleAtURL:exactPeerApp applicationsRoot:repairApps error:&error];
        if (error != nil || exactRepair.exactClonedFiles != 1)
            return Fail(@"unable to establish exact repair relationship");

        NSURL* deltaSourceApp = [repairApps URLByAppendingPathComponent:@"DeltaSource.app" isDirectory:YES];
        NSURL* deltaPeerApp = [repairApps URLByAppendingPathComponent:@"DeltaPeer.app" isDirectory:YES];
        [fm createDirectoryAtURL:deltaSourceApp withIntermediateDirectories:YES attributes:nil error:nil];
        NSURL* deltaRepairSource = [deltaSourceApp URLByAppendingPathComponent:@"Contents/delta.bin"];
        [fm createDirectoryAtURL:deltaRepairSource.URLByDeletingLastPathComponent
      withIntermediateDirectories:YES attributes:nil error:nil];
        if (!WritePattern(deltaRepairSource, 1024 * 1024, 131)) return Fail(@"unable to create delta repair source");
        [storage compactBundleAtURL:deltaSourceApp applicationsRoot:repairApps error:&error];
        [fm createDirectoryAtURL:deltaPeerApp withIntermediateDirectories:YES attributes:nil error:nil];
        NSURL* deltaRepairPeer = [deltaPeerApp URLByAppendingPathComponent:@"Contents/delta.bin"];
        [fm createDirectoryAtURL:deltaRepairPeer.URLByDeletingLastPathComponent
      withIntermediateDirectories:YES attributes:nil error:nil];
        if (!WritePattern(deltaRepairPeer, 1024 * 1024, 131)) return Fail(@"unable to create delta repair peer");
        int repairFD = open(deltaRepairPeer.fileSystemRepresentation, O_WRONLY | O_CLOEXEC);
        if (repairFD < 0) return Fail(@"unable to open delta repair peer");
        memset(patch, 0x71, sizeof(patch));
        if (pwrite(repairFD, patch, sizeof(patch), 640 * 1024) != sizeof(patch)) {
            close(repairFD); return Fail(@"unable to patch delta repair peer");
        }
        close(repairFD);
        MOSAICCompactStorageResult* deltaRepair =
            [storage compactBundleAtURL:deltaPeerApp applicationsRoot:repairApps error:&error];
        if (error != nil || deltaRepair.deltaClonedFiles != 1)
            return Fail(@"unable to establish delta repair relationship");

        // Simulate out-of-band removal: no forgetBundleAtURL call is made.
        [fm removeItemAtURL:exactSourceApp error:nil];
        [fm removeItemAtURL:deltaSourceApp error:nil];
        MOSAICCompactStorageResult* healed =
            [storage compactApplicationsRoot:repairApps error:&error];
        MOSAICCompactStorageStatistics* healedStats =
            [storage statisticsForApplicationsRoot:repairApps error:&error];
        if (error != nil || healed.reusedCompactedFiles != 0 || healed.clonedFiles != 0 ||
            healedStats.exactSharedFiles != 0 || healedStats.deltaSharedFiles != 0)
            return Fail(@"stale compact relationships were not repaired");

        NSURL* migrationApps = [root URLByAppendingPathComponent:@"MigrationApplications" isDirectory:YES];
        NSURL* migrationBundle = [migrationApps URLByAppendingPathComponent:@"Legacy.app" isDirectory:YES];
        [fm createDirectoryAtURL:migrationBundle withIntermediateDirectories:YES attributes:nil error:nil];
        if (!WritePattern([migrationBundle URLByAppendingPathComponent:@"payload.bin"], 512 * 1024, 31))
            return Fail(@"unable to create migration fixture");
        NSURL* migrationIndexDir = [migrationApps URLByAppendingPathComponent:@".mosaic-compact" isDirectory:YES];
        [fm createDirectoryAtURL:migrationIndexDir withIntermediateDirectories:YES attributes:nil error:nil];
        NSURL* legacyIndex = [migrationIndexDir URLByAppendingPathComponent:@"index-v1.plist"];
        NSDictionary* legacy = @{ @"version": @1, @"bootstrapped": @YES, @"anchors": @{} };
        if (![legacy writeToURL:legacyIndex atomically:YES]) return Fail(@"unable to write legacy index fixture");
        [storage compactBundleAtURL:migrationBundle applicationsRoot:migrationApps error:&error];
        NSURL* migratedIndex = [migrationIndexDir URLByAppendingPathComponent:@"index.plist"];
        if (error != nil || ![fm fileExistsAtPath:migratedIndex.path] || [fm fileExistsAtPath:legacyIndex.path])
            return Fail(@"legacy compact index did not migrate cleanly");

        NSURL* interruptedTemp = [migrationBundle URLByAppendingPathComponent:
            [NSString stringWithFormat:@".payload.bin.mosaic-clone-%@", NSUUID.UUID.UUIDString]];
        NSURL* keptHidden = [migrationBundle URLByAppendingPathComponent:@".note.mosaic-clone-keep"];
        if (!WritePattern(interruptedTemp, 4096, 5) || !WritePattern(keptHidden, 4096, 6))
            return Fail(@"unable to create interrupted temp fixture");
        NSError* cancelError = nil;
        __block NSUInteger visited = 0;
        [storage compactBundleAtURL:migrationBundle
                   applicationsRoot:migrationApps
                     shouldContinue:^BOOL {
            visited += 1;
            return NO;
        }
                              error:&cancelError];
        if (cancelError == nil || visited != 1 || [fm fileExistsAtPath:interruptedTemp.path] ||
            ![fm fileExistsAtPath:keptHidden.path])
            return Fail(@"compact storage did not sweep interrupted temp file cleanly");

        [fm removeItemAtURL:root error:nil];
        puts("mosaic compact storage harness passed");
        return 0;
    }
}
