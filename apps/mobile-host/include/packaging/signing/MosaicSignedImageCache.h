/*
 * Mosaic — reusable signed Mach-O cache publication.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validates freshness and atomically publishes signed generated dylibs.
 * Producers own transformation policy; this layer only owns cache integrity.
 */
#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT BOOL MOSAICSignedImageCacheIsCurrent(
    NSString* imagePath,
    NSString* versionPath,
    NSString* expectedVersion,
    NSArray<NSString*>* sourcePaths);

FOUNDATION_EXPORT BOOL MOSAICPublishSignedImageCache(
    NSData* signedImage,
    NSString* imagePath,
    NSString* versionPath,
    NSString* expectedVersion,
    NSError** error);

NS_ASSUME_NONNULL_END
