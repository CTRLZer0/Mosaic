/*
 * Mosaic — VFS destination picker.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: native folder destination browser for Files move operations.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@class MosaicVirtualFileSystem;

typedef void (^MosaicVFSDestinationHandler)(NSString* destinationVirtualPath);

@interface MosaicVFSDestinationPickerController : UITableViewController

- (instancetype)initWithFileSystem:(MosaicVirtualFileSystem*)fileSystem
                       currentPath:(NSString*)currentPath
                        completion:(MosaicVFSDestinationHandler)completion;

@end

NS_ASSUME_NONNULL_END
