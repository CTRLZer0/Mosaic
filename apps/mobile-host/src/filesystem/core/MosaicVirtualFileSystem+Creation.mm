/*
 * Mosaic — virtual filesystem creation helpers.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: safe empty-file creation inside writable Mosaic VFS mounts.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#import "MosaicVirtualFileSystem.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicVirtualFileSystem (CreationPrivate)
- (BOOL)validateName:(NSString*)name error:(NSError**)error;
- (BOOL)validateWritablePath:(NSString*)path error:(NSError**)error;
- (void)notifyChange;
@end

@implementation MosaicVirtualFileSystem (Creation)

- (BOOL)createEmptyFileNamed:(NSString*)name
          inVirtualDirectory:(NSString*)directoryPath
                       error:(NSError**)error {
    if (![self validateName:name error:error] ||
        ![self validateWritablePath:directoryPath error:error]) return NO;

    NSURL* directory = [self backingURLForVirtualPath:directoryPath error:error];
    if (directory == nil) return NO;

    NSURL* destination = [directory URLByAppendingPathComponent:name isDirectory:NO];
    if ([NSFileManager.defaultManager fileExistsAtPath:destination.path]) {
        if (error != NULL) {
            *error = [NSError errorWithDomain:@"dev.mosaic.vfs"
                                         code:11
                                     userInfo:@{NSLocalizedDescriptionKey:
                                         MOSAICL(@"filesystem.creation.an_item_with_this_name_already_exists")}];
        }
        return NO;
    }

    BOOL ok = [NSFileManager.defaultManager createFileAtPath:destination.path
                                                    contents:NSData.data
                                                  attributes:nil];
    if (!ok) {
        if (error != NULL) {
            *error = [NSError errorWithDomain:@"dev.mosaic.vfs"
                                         code:12
                                     userInfo:@{NSLocalizedDescriptionKey:
                                         MOSAICL(@"filesystem.creation.unable_to_create_the_file")}];
        }
        return NO;
    }
    [self notifyChange];
    return YES;
}

@end

NS_ASSUME_NONNULL_END
