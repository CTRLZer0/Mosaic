/*
 * Mosaic — disk-image importer.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: read-only DMG decoding/mounting boundary for application-library imports.
 * Changelog:
 * - 2026-08-27: add platform-independent Apple filesystem extraction path.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Extracts macOS application bundles from a disk image.
/// The backend owns decoding or mounting and returns only validated bundles.
@interface MOSAICDiskImage : NSObject

+ (nullable NSArray<NSURL*>*)extractApplicationBundlesAtURL:(NSURL*)imageURL
                                               toDirectory:(NSURL*)destinationDirectory
                                                     error:(NSError* _Nullable * _Nullable)error;

@end

NS_ASSUME_NONNULL_END
