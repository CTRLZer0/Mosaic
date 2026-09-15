/*
 * Mosaic — ZIP application importer.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: bounded ZIP extraction for application bundles.
 * Changelog: 2026-08-27 — standardized module header.
 */

#import "MosaicZip.h"

#import <zlib.h>
#import "MosaicLocalization.h"
#import "MosaicSecureExtraction.h"

NS_ASSUME_NONNULL_BEGIN

static const uint32_t MosaicZipEOCDSignature = 0x06054b50;
static const uint32_t MosaicZipCentralDirSignature = 0x02014b50;
static const uint16_t MosaicZipMethodStored = 0;
static const uint16_t MosaicZipMethodDeflate = 8;

static const NSUInteger MosaicZipMaximumEntryBytes = 512ull * 1024ull * 1024ull;

static BOOL MosaicZipReadU16(const uint8_t* bytes, NSUInteger length, NSUInteger offset,
                             uint16_t* value) {
    if (bytes == nullptr || value == nullptr || offset > length || length - offset < sizeof(uint16_t))
        return NO;
    uint16_t raw = 0;
    memcpy(&raw, bytes + offset, sizeof(raw));
    *value = CFSwapInt16LittleToHost(raw);
    return YES;
}

static BOOL MosaicZipReadU32(const uint8_t* bytes, NSUInteger length, NSUInteger offset,
                             uint32_t* value) {
    if (bytes == nullptr || value == nullptr || offset > length || length - offset < sizeof(uint32_t))
        return NO;
    uint32_t raw = 0;
    memcpy(&raw, bytes + offset, sizeof(raw));
    *value = CFSwapInt32LittleToHost(raw);
    return YES;
}

@interface MosaicZip ()
+ (nullable NSData*)readArchive:(NSURL*)archiveURL error:(NSError**)error;
@end

@implementation MosaicZip

+ (nullable NSArray<NSString*>*)extractArchiveAtURL:(NSURL*)archiveURL
                                       toDirectory:(NSURL*)destinationDirectory
                                             error:(NSError**)error {
    NSData* data = [self readArchive:archiveURL error:error];
    if (data == nil) return nil;

    NSFileManager* fileManager = NSFileManager.defaultManager;
    if (![fileManager createDirectoryAtURL:destinationDirectory
               withIntermediateDirectories:YES attributes:nil error:error]) return nil;
    int rootFD = MOSAICOpenExtractionRoot(destinationDirectory);
    if (rootFD < 0) {
        if (error != nullptr) *error = [NSError errorWithDomain:@"dev.mosaic.zip" code:3 userInfo:@{
            NSLocalizedDescriptionKey : @"ZIP destination contains an unsafe directory component."
        }];
        return nil;
    }
    close(rootFD);

    const uint8_t* bytes = (const uint8_t*)data.bytes;
    const NSUInteger length = data.length;
    if (length < 22) {
        if (error != nullptr) *error = [NSError errorWithDomain:@"dev.mosaic.zip" code:1 userInfo:@{
            NSLocalizedDescriptionKey : MOSAICL(@"archive.zip.invalid_zip_archive_eocd_not_found")
        }];
        return nil;
    }

    NSInteger eocdOffset = -1;
    const NSUInteger searchStart = length >= 22 + 65535 ? length - 22 - 65535 : 0;
    for (NSInteger i = (NSInteger)length - 22; i >= (NSInteger)searchStart; --i) {
        uint32_t signature = 0;
        uint16_t commentLength = 0;
        if (!MosaicZipReadU32(bytes, length, (NSUInteger)i, &signature) ||
            signature != MosaicZipEOCDSignature ||
            !MosaicZipReadU16(bytes, length, (NSUInteger)i + 20, &commentLength)) continue;
        if ((NSUInteger)i <= length - 22 && commentLength == length - ((NSUInteger)i + 22)) {
            eocdOffset = i;
            break;
        }
    }
    if (eocdOffset < 0) {
        if (error != nullptr) *error = [NSError errorWithDomain:@"dev.mosaic.zip" code:1 userInfo:@{
            NSLocalizedDescriptionKey : MOSAICL(@"archive.zip.invalid_zip_archive_eocd_not_found")
        }];
        return nil;
    }

    uint16_t diskNumber = 0, directoryDisk = 0, entriesOnDisk = 0, entryCount = 0;
    uint32_t centralDirSize = 0, centralDirOffset = 0;
    const NSUInteger eocd = (NSUInteger)eocdOffset;
    if (!MosaicZipReadU16(bytes, length, eocd + 4, &diskNumber) ||
        !MosaicZipReadU16(bytes, length, eocd + 6, &directoryDisk) ||
        !MosaicZipReadU16(bytes, length, eocd + 8, &entriesOnDisk) ||
        !MosaicZipReadU16(bytes, length, eocd + 10, &entryCount) ||
        !MosaicZipReadU32(bytes, length, eocd + 12, &centralDirSize) ||
        !MosaicZipReadU32(bytes, length, eocd + 16, &centralDirOffset) ||
        diskNumber != 0 || directoryDisk != 0 || entriesOnDisk != entryCount ||
        centralDirOffset > length || centralDirSize > length - centralDirOffset) {
        if (error != nullptr) *error = [NSError errorWithDomain:@"dev.mosaic.zip" code:2 userInfo:@{
            NSLocalizedDescriptionKey : MOSAICL(@"archive.zip.corrupted_zip_archive_invalid_directory_entry")
        }];
        return nil;
    }

    NSMutableArray<NSString*>* extractedPaths = [NSMutableArray array];
    NSUInteger cursor = centralDirOffset;
    for (uint16_t i = 0; i < entryCount; ++i) {
        if (cursor > length || length - cursor < 46) return nil;
        uint32_t signature = 0, compressedSize = 0, uncompressedSize = 0, localHeaderOffset = 0;
        uint16_t method = 0, flags = 0, nameLength = 0, extraLength = 0, commentLength = 0;
        if (!MosaicZipReadU32(bytes, length, cursor, &signature) ||
            !MosaicZipReadU16(bytes, length, cursor + 8, &flags) ||
            !MosaicZipReadU16(bytes, length, cursor + 10, &method) ||
            !MosaicZipReadU32(bytes, length, cursor + 20, &compressedSize) ||
            !MosaicZipReadU32(bytes, length, cursor + 24, &uncompressedSize) ||
            !MosaicZipReadU16(bytes, length, cursor + 28, &nameLength) ||
            !MosaicZipReadU16(bytes, length, cursor + 30, &extraLength) ||
            !MosaicZipReadU16(bytes, length, cursor + 32, &commentLength) ||
            !MosaicZipReadU32(bytes, length, cursor + 42, &localHeaderOffset) ||
            signature != MosaicZipCentralDirSignature) return nil;

        const uint64_t recordSize64 = 46ull + nameLength + extraLength + commentLength;
        if (recordSize64 > length - cursor) return nil;
        NSString* entryName = [[NSString alloc] initWithBytes:bytes + cursor + 46
            length:nameLength encoding:NSUTF8StringEncoding];
        if (entryName == nil) entryName = [[NSString alloc] initWithBytes:bytes + cursor + 46
            length:nameLength encoding:NSISOLatin1StringEncoding];
        cursor += (NSUInteger)recordSize64;
        if (entryName.length == 0 || (flags & 1u) != 0) continue;

        NSArray<NSString*>* components = [entryName componentsSeparatedByString:@"/"];
        BOOL unsafe = [entryName hasPrefix:@"/"];
        for (NSString* component in components) {
            if ([component isEqualToString:@".."] || [component isEqualToString:@"."] ||
                [component isEqualToString:@"~"]) { unsafe = YES; break; }
        }
        if (unsafe) continue;

        const BOOL isDirectory = [entryName hasSuffix:@"/"];
        NSString* cleanedName = [entryName stringByTrimmingCharactersInSet:
            [NSCharacterSet characterSetWithCharactersInString:@"/"]];
        if (cleanedName.length == 0) continue;
        if (isDirectory) {
            if (!MOSAICSecureEnsureExtractionDirectory(destinationDirectory, cleanedName)) return nil;
            continue;
        }
        if (uncompressedSize > MosaicZipMaximumEntryBytes) return nil;

        uint32_t localSignature = 0;
        uint16_t localNameLength = 0, localExtraLength = 0;
        if (!MosaicZipReadU32(bytes, length, localHeaderOffset, &localSignature) ||
            localSignature != 0x04034b50u ||
            !MosaicZipReadU16(bytes, length, (NSUInteger)localHeaderOffset + 26, &localNameLength) ||
            !MosaicZipReadU16(bytes, length, (NSUInteger)localHeaderOffset + 28, &localExtraLength)) return nil;
        const uint64_t payloadOffset64 = (uint64_t)localHeaderOffset + 30ull + localNameLength + localExtraLength;
        if (payloadOffset64 > length || compressedSize > length - (NSUInteger)payloadOffset64) return nil;
        NSData* payload = [NSData dataWithBytes:bytes + (NSUInteger)payloadOffset64 length:compressedSize];
        NSData* output = nil;
        if (method == MosaicZipMethodStored) {
            if (compressedSize != uncompressedSize) return nil;
            output = payload;
        } else if (method == MosaicZipMethodDeflate) {
            output = [self inflate:payload expectedLength:uncompressedSize];
        } else {
            continue;
        }
        if (output == nil || output.length != uncompressedSize ||
            !MOSAICSecureWriteExtractionFile(destinationDirectory, cleanedName, output)) return nil;
        [extractedPaths addObject:cleanedName];
    }
    return [extractedPaths copy];
}

+ (nullable NSData*)readArchive:(NSURL*)archiveURL error:(NSError**)error {
    return [NSData dataWithContentsOfURL:archiveURL options:0 error:error];
}

+ (nullable NSData*)inflate:(NSData*)compressed expectedLength:(NSUInteger)expectedLength {
    if (compressed.length == 0) {
        return [NSData data];
    }

    z_stream stream;
    memset(&stream, 0, sizeof(stream));
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
        return nil;
    }

    if (expectedLength > MosaicZipMaximumEntryBytes) return nil;
    NSMutableData* output = [NSMutableData dataWithCapacity:
        MIN(expectedLength, (NSUInteger)(1024 * 1024))];
    const uint8_t* input = (const uint8_t*)compressed.bytes;
    NSUInteger inputOffset = 0;
    uint8_t buffer[65536];

    int result = Z_OK;
    while (result != Z_STREAM_END) {
        if (stream.avail_in == 0 && inputOffset < compressed.length) {
            NSUInteger chunk = MIN(compressed.length - inputOffset, sizeof(buffer));
            stream.next_in = (Bytef*)(input + inputOffset);
            stream.avail_in = (uInt)chunk;
            inputOffset += chunk;
        }
        stream.next_out = buffer;
        stream.avail_out = sizeof(buffer);
        result = inflate(&stream, Z_NO_FLUSH);
        if (result != Z_OK && result != Z_STREAM_END && result != Z_BUF_ERROR) {
            inflateEnd(&stream);
            return nil;
        }
        NSUInteger produced = sizeof(buffer) - stream.avail_out;
        if (produced > 0) {
            if (output.length > expectedLength || produced > expectedLength - output.length) {
                inflateEnd(&stream);
                return nil;
            }
            [output appendBytes:buffer length:produced];
        }
        if (result == Z_STREAM_END) {
            break;
        }
        if (stream.avail_in == 0 && inputOffset >= compressed.length && produced == 0) {
            break;  // No more input and nothing produced: stop.
        }
    }

    inflateEnd(&stream);
    if (result != Z_STREAM_END || output.length != expectedLength) return nil;
    return [output copy];
}

+ (NSArray<NSURL*>*)appBundlesInDirectory:(NSURL*)directory {
    NSMutableArray<NSURL*>* bundles = [NSMutableArray array];
    NSDirectoryEnumerator* enumerator =
        [NSFileManager.defaultManager enumeratorAtURL:directory
                            includingPropertiesForKeys:@[ NSURLIsDirectoryKey ]
                                               options:0
                                          errorHandler:nil];
    for (NSURL* url in enumerator) {
        NSNumber* isDirectory = nil;
        [url getResourceValue:&isDirectory forKey:NSURLIsDirectoryKey error:nil];
        if (!isDirectory.boolValue) {
            continue;
        }
        if ([url.pathExtension isEqualToString:@"app"]) {
            [bundles addObject:url];
            [enumerator skipDescendants];
        }
    }
    return [bundles copy];
}

@end

NS_ASSUME_NONNULL_END
