/*
 * Mosaic — disk-image importer.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: read-only DMG extraction boundary for application-library imports.
 * Changelog:
 * - 2026-08-27: add safe application extraction from mounted disk images.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Extracts top-level macOS application bundles from a disk image.
/// The platform backend owns mounting and always detaches before returning.
@interface MOSAICDiskImage : NSObject

+ (nullable NSArray<NSURL*>*)extractApplicationBundlesAtURL:(NSURL*)imageURL
                                               toDirectory:(NSURL*)destinationDirectory
                                                     error:(NSError* _Nullable * _Nullable)error;

@end

NS_ASSUME_NONNULL_END
