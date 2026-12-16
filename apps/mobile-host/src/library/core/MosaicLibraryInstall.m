// SPDX-License-Identifier: AGPL-3.0-only
#import "MosaicLibraryInstall.h"

static void RestoreBackup(NSFileManager* files, NSURL* backup, NSURL* destination) {
    NSError* error = nil;
    if (![files moveItemAtURL:backup toURL:destination error:&error]) {
        NSLog(@"[MosaicLibrary] Could not restore %@ from its backup: %@",
              destination.lastPathComponent, error.localizedDescription);
    }
}

BOOL MOSAICInstallLibraryBundle(
    NSURL* stagedBundle, NSURL* destination,
    BOOL (^writeIndex)(NSError** error), NSError** error) {
    NSFileManager* files = NSFileManager.defaultManager;
    NSURL* root = destination.URLByDeletingLastPathComponent;
    NSString* transactionName = [NSString stringWithFormat:@".%@.%@",
        destination.lastPathComponent, NSUUID.UUID.UUIDString];
    NSURL* incoming = [root URLByAppendingPathComponent:
        [transactionName stringByAppendingPathExtension:@"install"] isDirectory:YES];
    // Finish any cross-volume copy before moving the previous bundle out of the way.
    @try {
        if (![files moveItemAtURL:stagedBundle toURL:incoming error:error]) return NO;

        NSURL* backup = nil;
        if ([files fileExistsAtPath:destination.path]) {
            backup = [root URLByAppendingPathComponent:
                [transactionName stringByAppendingPathExtension:@"backup"] isDirectory:YES];
            if (![files moveItemAtURL:destination toURL:backup error:error]) return NO;
        }

        if (![files moveItemAtURL:incoming toURL:destination error:error]) {
            if (backup != nil) RestoreBackup(files, backup, destination);
            return NO;
        }

        if (!writeIndex(error)) {
            NSError* cleanupError = nil;
            if (![files removeItemAtURL:destination error:&cleanupError]) {
                NSLog(@"[MosaicLibrary] Could not remove unregistered bundle %@: %@",
                      destination.lastPathComponent, cleanupError.localizedDescription);
            }
            if (backup != nil) RestoreBackup(files, backup, destination);
            return NO;
        }

        if (backup != nil) [files removeItemAtURL:backup error:nil];
        return YES;
    } @finally {
        [files removeItemAtURL:incoming error:nil];
    }
}
