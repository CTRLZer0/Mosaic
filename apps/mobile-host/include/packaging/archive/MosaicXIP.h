/*
 * Mosaic — XIP application importer.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: command-free extraction of Apple XIP application archives.
 * Changelog:
 * - 2026-09-02 — initial implementation.
 */

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

typedef void (^MOSAICXIPProgressHandler)(double fraction);

@interface MOSAICXIP : NSObject

+ (nullable NSArray<NSURL*>*)extractApplicationBundlesAtURL:(NSURL*)xipURL
                                                toDirectory:(NSURL*)destinationDirectory
                                                   progress:(nullable MOSAICXIPProgressHandler)progress
                                                      error:(NSError**)error;

@end

NS_ASSUME_NONNULL_END
