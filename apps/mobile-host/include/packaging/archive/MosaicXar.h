/*
 * Mosaic — bounded XAR container reader.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: safe, command-free extraction of selected files from Apple XAR containers.
 * Changelog:
 * - 2026-09-02 — initial PKG/XIP import backend.
 */

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@interface MOSAICXar : NSObject

/// Extracts regular-file entries from a XAR archive. When `basenames` is
/// non-nil, only entries whose final path component is in the set are written.
/// Returned strings are the extracted relative paths.
+ (nullable NSArray<NSString*>*)extractArchiveAtURL:(NSURL*)archiveURL
                                        toDirectory:(NSURL*)destinationDirectory
                                 selectingBasenames:(nullable NSSet<NSString*>*)basenames
                                              error:(NSError**)error;

@end

NS_ASSUME_NONNULL_END
