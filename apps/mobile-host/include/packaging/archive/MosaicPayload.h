/*
 * Mosaic — Apple installer payload decoder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Apple block-compression/gzip/raw CPIO decoding shared by PKG and XIP import.
 * Changelog:
 * - 2026-09-02 — document pbzx/pbzz/pbz4/pbze support.
 * - 2026-09-02 — initial implementation.
 */

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@interface MOSAICPayload : NSObject

/// Converts raw CPIO, gzip, or Apple's pbz{codec} block-compression framing
/// (LZMA, zlib, LZ4 and LZFSE) into a CPIO staging file.
+ (BOOL)decodePayloadAtURL:(NSURL*)payloadURL
                 toCPIOURL:(NSURL*)cpioURL
                     error:(NSError**)error;

/// Extracts a newc/crc CPIO stream without following archive-created symlinks.
+ (BOOL)extractCPIOAtURL:(NSURL*)cpioURL
             toDirectory:(NSURL*)destinationDirectory
                   error:(NSError**)error;

@end

NS_ASSUME_NONNULL_END
