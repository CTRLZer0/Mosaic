// SPDX-License-Identifier: AGPL-3.0-only
#import "MosaicLibraryInstall.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kLibraryIndexFileName = @".library.json";
static NSString* const kTransactionSuffix = @".mosaic-tx";
static NSString* const kInstallSuffix = @".install";

static BOOL SafeSingleComponentName(id _Nullable value) {
    if (![value isKindOfClass:NSString.class]) return NO;
    NSString* name = (NSString*)value;
    if (name.length == 0 || [name isEqualToString:@"."] || [name isEqualToString:@".."]) return NO;
    return [name rangeOfString:@"/"].location == NSNotFound &&
           [name rangeOfString:@"\\"].location == NSNotFound;
}

static BOOL RestoreBackup(NSFileManager* files, NSURL* backup, NSURL* destination) {
    NSError* error = nil;
    if ([files moveItemAtURL:backup toURL:destination error:&error]) {
        return YES;
    }
    NSLog(@"[MosaicLibrary] Could not restore %@ from its backup: %@",
          destination.lastPathComponent, error.localizedDescription);
    return NO;
}

NSArray<NSDictionary<NSString*, id>*>* _Nullable MOSAICLoadLibraryIndexRecords(
    NSURL* applicationsRoot,
    BOOL* _Nullable removedDuplicates,
    NSError* _Nullable * _Nullable error) {
    if (removedDuplicates != NULL) *removedDuplicates = NO;
    NSFileManager* files = NSFileManager.defaultManager;
    NSURL* index = [applicationsRoot URLByAppendingPathComponent:kLibraryIndexFileName];
    if (![files fileExistsAtPath:index.path]) {
        return @[];
    }
    NSData* data = [NSData dataWithContentsOfURL:index options:0 error:error];
    if (data == nil) return nil;

    id parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:error];
    if (parsed == nil) return nil;
    if (![parsed isKindOfClass:NSArray.class]) {
        if (error != NULL) {
            *error = [NSError errorWithDomain:@"dev.mosaic.library"
                                         code:12
                                     userInfo:@{
                NSLocalizedDescriptionKey : @"Library index root is not an array."
            }];
        }
        return nil;
    }

    NSMutableArray<NSDictionary<NSString*, id>*>* valid = [NSMutableArray array];
    NSMutableSet<NSString*>* seenRelativePaths = [NSMutableSet set];
    for (id rawItem in (NSArray*)parsed) {
        if (![rawItem isKindOfClass:NSDictionary.class]) continue;
        NSDictionary* item = (NSDictionary*)rawItem;
        id entryID = item[@"id"];
        id name = item[@"name"];
        id relativePath = item[@"relativePath"];
        if ([entryID isKindOfClass:NSString.class] && [(NSString*)entryID length] > 0 &&
            [name isKindOfClass:NSString.class] && [(NSString*)name length] > 0 &&
            SafeSingleComponentName(relativePath)) {
            NSString* key = (NSString*)relativePath;
            if (![seenRelativePaths containsObject:key]) {
                [seenRelativePaths addObject:key];
                [valid addObject:item];
            } else if (removedDuplicates != NULL) {
                *removedDuplicates = YES;
            }
        } else if ([relativePath isKindOfClass:NSString.class] &&
                   [seenRelativePaths containsObject:(NSString*)relativePath]) {
            if (removedDuplicates != NULL) *removedDuplicates = YES;
        }
    }
    return [valid copy];
}

BOOL MOSAICWriteLibraryIndexRecords(
    NSArray<NSDictionary<NSString*, id>*>* records,
    NSURL* applicationsRoot,
    NSError* _Nullable * _Nullable error) {
    if (![NSFileManager.defaultManager createDirectoryAtURL:applicationsRoot
                               withIntermediateDirectories:YES
                                                attributes:nil
                                                     error:error]) {
        return NO;
    }
    NSData* data = [NSJSONSerialization dataWithJSONObject:records
                                                   options:NSJSONWritingPrettyPrinted
                                                     error:error];
    if (data == nil) return NO;
    NSURL* index = [applicationsRoot URLByAppendingPathComponent:kLibraryIndexFileName];
    return [data writeToURL:index options:NSDataWritingAtomic error:error];
}

void MOSAICRecoverLibraryTransactions(
    NSURL* applicationsRoot,
    NSSet<NSString*>* committedEntryIDs,
    NSSet<NSString*>* committedRelativePaths) {
    NSFileManager* files = NSFileManager.defaultManager;
    NSArray<NSURL*>* children = [files contentsOfDirectoryAtURL:applicationsRoot
                                    includingPropertiesForKeys:@[NSURLIsRegularFileKey, NSURLIsDirectoryKey]
                                                       options:0
                                                         error:nil];
    if (children.count == 0) return;

    NSMutableSet<NSString*>* retainedArtifacts = [NSMutableSet set];
    for (NSURL* child in children) {
        NSString* name = child.lastPathComponent;
        if (![name hasPrefix:@"."] || ![name hasSuffix:kTransactionSuffix]) continue;

        NSDictionary* tx = [NSDictionary dictionaryWithContentsOfURL:child];
        if (![tx isKindOfClass:NSDictionary.class]) {
            [files removeItemAtURL:child error:nil];
            continue;
        }

        NSString* bundle = SafeSingleComponentName(tx[@"bundle"]) ? tx[@"bundle"] : nil;
        NSString* installName = SafeSingleComponentName(tx[@"install"]) ? tx[@"install"] : nil;
        NSString* backupName = SafeSingleComponentName(tx[@"backup"]) ? tx[@"backup"] : nil;
        NSString* entryID = [tx[@"entryID"] isKindOfClass:NSString.class] ? tx[@"entryID"] : @"";
        if (bundle == nil || installName == nil || backupName == nil) {
            [files removeItemAtURL:child error:nil];
            continue;
        }

        NSURL* destination = [applicationsRoot URLByAppendingPathComponent:bundle isDirectory:YES];
        NSURL* incoming = [applicationsRoot URLByAppendingPathComponent:installName isDirectory:YES];
        NSURL* backup = [applicationsRoot URLByAppendingPathComponent:backupName isDirectory:YES];
        BOOL committed = entryID.length > 0 && [committedEntryIDs containsObject:entryID];

        if (committed) {
            BOOL backupCleared = YES;
            if ([files fileExistsAtPath:backup.path]) {
                backupCleared = [files removeItemAtURL:backup error:nil];
                if (!backupCleared) [retainedArtifacts addObject:backupName];
            }
            if ([files fileExistsAtPath:incoming.path]) [files removeItemAtURL:incoming error:nil];
            if (backupCleared) [files removeItemAtURL:child error:nil];
            continue;
        }

        BOOL resolved = YES;
        if ([files fileExistsAtPath:backup.path]) {
            if ([files fileExistsAtPath:destination.path]) {
                resolved = [files removeItemAtURL:destination error:nil];
            }
            if (resolved) {
                resolved = RestoreBackup(files, backup, destination);
            }
            if (!resolved) {
                [retainedArtifacts addObject:backupName];
            }
            if ([files fileExistsAtPath:incoming.path]) {
                [files removeItemAtURL:incoming error:nil];
            }
        } else if ([files fileExistsAtPath:incoming.path]) {
            [files removeItemAtURL:incoming error:nil];
        } else if ([files fileExistsAtPath:destination.path] &&
                   ![committedRelativePaths containsObject:bundle]) {
            resolved = [files removeItemAtURL:destination error:nil];
        }

        if (resolved) {
            [files removeItemAtURL:child error:nil];
        }
    }

    for (NSURL* child in children) {
        NSString* name = child.lastPathComponent;
        if (![name hasPrefix:@"."] || [retainedArtifacts containsObject:name]) continue;
        if ([name hasSuffix:kInstallSuffix]) {
            [files removeItemAtURL:child error:nil];
        }
    }
}

BOOL MOSAICInstallLibraryBundle(
    NSURL* stagedBundle,
    NSURL* destination,
    NSString* _Nullable entryID,
    BOOL (^writeIndex)(NSError* _Nullable * _Nullable error),
    NSError* _Nullable * _Nullable error) {
    NSFileManager* files = NSFileManager.defaultManager;
    NSURL* root = destination.URLByDeletingLastPathComponent;
    if (![files createDirectoryAtURL:root
         withIntermediateDirectories:YES
                          attributes:nil
                               error:error]) {
        return NO;
    }

    NSString* transactionName = [NSString stringWithFormat:@".%@.%@",
        destination.lastPathComponent, NSUUID.UUID.UUIDString];
    NSURL* incoming = [root URLByAppendingPathComponent:
        [transactionName stringByAppendingString:kInstallSuffix] isDirectory:YES];
    NSURL* backup = [root URLByAppendingPathComponent:
        [transactionName stringByAppendingPathExtension:@"backup"] isDirectory:YES];
    NSURL* marker = [root URLByAppendingPathComponent:
        [transactionName stringByAppendingString:kTransactionSuffix] isDirectory:NO];

    NSDictionary* tx = @{
        @"bundle": destination.lastPathComponent,
        @"entryID": entryID != nil ? entryID : @"",
        @"install": incoming.lastPathComponent,
        @"backup": backup.lastPathComponent,
    };
    NSData* markerData = [NSPropertyListSerialization dataWithPropertyList:tx
                                                                  format:NSPropertyListBinaryFormat_v1_0
                                                                 options:0
                                                                   error:error];
    if (markerData == nil || ![markerData writeToURL:marker options:NSDataWritingAtomic error:error]) {
        return NO;
    }

    BOOL keepMarker = NO;
    BOOL hasBackup = NO;
    // Finish any cross-volume copy before moving the previous bundle out of the way.
    @try {
        if (![files moveItemAtURL:stagedBundle toURL:incoming error:error]) return NO;

        if ([files fileExistsAtPath:destination.path]) {
            if (![files moveItemAtURL:destination toURL:backup error:error]) return NO;
            hasBackup = YES;
        }

        if (![files moveItemAtURL:incoming toURL:destination error:error]) {
            if (hasBackup && !RestoreBackup(files, backup, destination)) {
                keepMarker = YES;
            }
            return NO;
        }

        if (!writeIndex(error)) {
            NSError* cleanupError = nil;
            BOOL removedUncommitted = [files removeItemAtURL:destination error:&cleanupError];
            if (!removedUncommitted) {
                NSLog(@"[MosaicLibrary] Could not remove unregistered bundle %@: %@",
                      destination.lastPathComponent, cleanupError.localizedDescription);
            }
            if (hasBackup) {
                if (!removedUncommitted || !RestoreBackup(files, backup, destination)) {
                    keepMarker = YES;
                }
            } else if (!removedUncommitted) {
                keepMarker = YES;
            }
            return NO;
        }

        if (hasBackup && ![files removeItemAtURL:backup error:nil]) {
            keepMarker = YES;
        }
        return YES;
    } @finally {
        [files removeItemAtURL:incoming error:nil];
        if (!keepMarker) {
            [files removeItemAtURL:marker error:nil];
        }
    }
}

BOOL MOSAICInstallAndCompactLibraryBundle(
    NSURL* stagedBundle,
    NSURL* destination,
    NSString* _Nullable entryID,
    BOOL (^ _Nullable runLocked)(BOOL (^installStep)(NSError* _Nullable * _Nullable error),
                                   NSError* _Nullable * _Nullable error),
    BOOL (^writeIndex)(NSError* _Nullable * _Nullable error),
    void (^ _Nullable compactBundle)(NSURL* installedBundle),
    NSError* _Nullable * _Nullable error) {
    BOOL (^installStep)(NSError* _Nullable * _Nullable stepError) = ^BOOL(NSError** stepError) {
        return MOSAICInstallLibraryBundle(stagedBundle, destination, entryID, writeIndex, stepError);
    };
    BOOL installed = runLocked != nil ? runLocked(installStep, error) : installStep(error);
    if (!installed) {
        return NO;
    }
    if (compactBundle != nil) {
        compactBundle(destination);
    }
    return YES;
}

NS_ASSUME_NONNULL_END
