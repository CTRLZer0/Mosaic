/*
 * Mosaic — native system file explorer.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Finder-style browser for the curated Mosaic VFS namespace.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Finder-style Mosaic system application. It can only resolve virtual paths
/// exported by MosaicVirtualFileSystem and never exposes arbitrary iOS paths.
@interface MosaicSystemFilesController : UIViewController

- (instancetype)initWithVirtualPath:(NSString*)virtualPath;
@property(nonatomic, readonly, copy) NSString* currentVirtualPath;

/// Navigate an existing Files window to a VFS location.
- (void)openVirtualPath:(NSString*)virtualPath;

@end

NS_ASSUME_NONNULL_END
