/*
 * Mosaic — compact iPhone VFS browser.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: phone-native navigation over MosaicVirtualFileSystem.
 * Changelog:
 * - 2026-08-29: initial compact Files presentation.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface MosaicPhoneFilesController : UITableViewController
- (instancetype)initWithVirtualPath:(NSString*)virtualPath;
@property(nonatomic, readonly, copy) NSString* currentVirtualPath;
@end

NS_ASSUME_NONNULL_END
