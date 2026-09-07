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

        MOSAICCompactStorage* storage = MOSAICCompactStorage.sharedStorage;
        NSError* error = nil;
        MOSAICCompactStorageResult* first = [storage compactBundleAtURL:appA applicationsRoot:apps error:&error];
        if (error != nil) return Fail([@"first compaction failed: " stringByAppendingString:error.description]);
        if (first.clonedFiles != 0) return Fail(@"first unique payload unexpectedly cloned");

        [fm createDirectoryAtURL:appB withIntermediateDirectories:YES attributes:nil error:nil];
        NSURL* beta = [appB URLByAppendingPathComponent:@"payload.bin"];
        if (!WritePattern(beta, 1024 * 1024, 17)) return Fail(@"unable to create duplicate fixture payload");
        chmod(beta.fileSystemRepresentation, 0600);
        NSURL* outside = [root URLByAppendingPathComponent:@"outside.bin"];
        if (!WritePattern(outside, 8192, 9)) return Fail(@"unable to create outside fixture");
        NSURL* link = [appB URLByAppendingPathComponent:@"outside-link"];
        if (symlink(outside.fileSystemRepresentation, link.fileSystemRepresentation) != 0)
            return Fail(@"unable to create symlink fixture");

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

        [fm removeItemAtURL:root error:nil];
        puts("mosaic compact storage harness passed");
        return 0;
    }
}
