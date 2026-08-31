/*
 * Mosaic — ZIP application importer.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: bounded ZIP extraction for application bundles.
 * Changelog: 2026-08-27 — standardized module header.
 */

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Extracts stored and deflate ZIP entries without external dependencies
/// beyond zlib, while rejecting path traversal.
@interface MosaicZip : NSObject

/// Extracts `archiveURL` into `destinationDirectory` (created if needed).
/// Returns the list of extracted relative paths, or nil + error on failure.
+ (nullable NSArray<NSString*>*)extractArchiveAtURL:(NSURL*)archiveURL
                                       toDirectory:(NSURL*)destinationDirectory
                                             error:(NSError**)error;

/// Recursively finds .app bundles inside `directory`.
+ (NSArray<NSURL*>*)appBundlesInDirectory:(NSURL*)directory;

@end

NS_ASSUME_NONNULL_END
