/*
 * Mosaic — native guest VFS file picker.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@class MosaicVirtualFileSystem;

typedef NS_ENUM(NSInteger, MosaicVFSFilePickerMode) {
    MosaicVFSFilePickerModeOpenFile = 0,
    MosaicVFSFilePickerModeOpenFiles,
    MosaicVFSFilePickerModeSelectDirectory,
    MosaicVFSFilePickerModeSaveFile,
};

typedef void (^MosaicVFSFilePickerCompletion)(NSArray<NSString*>* virtualPaths, BOOL accepted);

@interface MosaicVFSFilePickerController : UITableViewController

- (instancetype)initWithFileSystem:(MosaicVirtualFileSystem*)fileSystem
                       currentPath:(NSString*)currentPath
                              mode:(MosaicVFSFilePickerMode)mode
                             title:(nullable NSString*)title
                     suggestedName:(nullable NSString*)suggestedName
                       nameFilters:(NSArray<NSString*>*)nameFilters
                        completion:(MosaicVFSFilePickerCompletion)completion;

@end

NS_ASSUME_NONNULL_END
