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

NS_ASSUME_NONNULL_BEGIN

static const uint32_t MosaicZipEOCDSignature = 0x06054b50;
static const uint32_t MosaicZipCentralDirSignature = 0x02014b50;
static const uint16_t MosaicZipMethodStored = 0;
static const uint16_t MosaicZipMethodDeflate = 8;

@interface MosaicZip ()
+ (nullable NSData*)readArchive:(NSURL*)archiveURL error:(NSError**)error;
@end

@implementation MosaicZip

+ (nullable NSArray<NSString*>*)extractArchiveAtURL:(NSURL*)archiveURL
                                       toDirectory:(NSURL*)destinationDirectory
                                             error:(NSError**)error {
    NSData* data = [self readArchive:archiveURL error:error];
    if (!data) {
        return nil;
    }

    NSFileManager* fileManager = NSFileManager.defaultManager;
    [fileManager createDirectoryAtURL:destinationDirectory
          withIntermediateDirectories:YES
                           attributes:nil
                                error:nil];

    const uint8_t* bytes = (const uint8_t*)data.bytes;
    NSUInteger length = data.length;

    // Locate the End of Central Directory: search backwards over the last
    // 64KB + 22 bytes for the EOCD signature.
    NSInteger eocdOffset = -1;
    NSUInteger searchStart = length >= 22 + 65535 ? length - 22 - 65535 : 0;
    for (NSInteger i = (NSInteger)length - 22; i >= (NSInteger)searchStart; --i) {
        uint32_t signature = CFSwapInt32LittleToHost(*(uint32_t*)(bytes + i));
        if (signature != MosaicZipEOCDSignature) {
            continue;
        }
        uint16_t commentLength = CFSwapInt16LittleToHost(*(uint16_t*)(bytes + i + 20));
        if ((NSUInteger)i + 22 + commentLength == length) {
            eocdOffset = i;
            break;
        }
    }
    if (eocdOffset < 0) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.zip" code:1 userInfo:@{
                NSLocalizedDescriptionKey : MOSAICL(@"archive.zip.invalid_zip_archive_eocd_not_found")
            }];
        }
        return nil;
    }

    uint16_t entryCount = CFSwapInt16LittleToHost(*(uint16_t*)(bytes + eocdOffset + 10));
    uint32_t centralDirOffset =
        CFSwapInt32LittleToHost(*(uint32_t*)(bytes + eocdOffset + 16));

    NSMutableArray<NSString*>* extractedPaths = [NSMutableArray array];
    NSUInteger cursor = centralDirOffset;

    for (uint16_t i = 0; i < entryCount; ++i) {
        if (cursor + 46 > length) {
            break;
        }
        uint32_t signature = CFSwapInt32LittleToHost(*(uint32_t*)(bytes + cursor));
        if (signature != MosaicZipCentralDirSignature) {
            if (error != nullptr) {
                *error = [NSError errorWithDomain:@"dev.mosaic.zip" code:2 userInfo:@{
                    NSLocalizedDescriptionKey : MOSAICL(@"archive.zip.corrupted_zip_archive_invalid_directory_entry")
                }];
            }
            return nil;
        }

        uint16_t method = CFSwapInt16LittleToHost(*(uint16_t*)(bytes + cursor + 10));
        uint16_t flags = CFSwapInt16LittleToHost(*(uint16_t*)(bytes + cursor + 8));
        uint32_t compressedSize = CFSwapInt32LittleToHost(*(uint32_t*)(bytes + cursor + 20));
        uint32_t uncompressedSize = CFSwapInt32LittleToHost(*(uint32_t*)(bytes + cursor + 24));
        uint16_t nameLength = CFSwapInt16LittleToHost(*(uint16_t*)(bytes + cursor + 28));
        uint16_t extraLength = CFSwapInt16LittleToHost(*(uint16_t*)(bytes + cursor + 30));
        uint16_t commentLength = CFSwapInt16LittleToHost(*(uint16_t*)(bytes + cursor + 32));
        uint32_t localHeaderOffset = CFSwapInt32LittleToHost(*(uint32_t*)(bytes + cursor + 42));

        NSString* entryName = [[NSString alloc]
            initWithBytes:bytes + cursor + 46
                   length:nameLength
                 encoding:NSUTF8StringEncoding];
        if (entryName == nil) {
            entryName = [[NSString alloc]
                initWithBytes:bytes + cursor + 46
                       length:nameLength
                     encoding:NSISOLatin1StringEncoding];
        }

        cursor += 46 + nameLength + extraLength + commentLength;

        if (entryName.length == 0) {
            continue;
        }
        // Path traversal protection.
        NSArray<NSString*>* components =
            [entryName componentsSeparatedByString:@"/"];
        BOOL unsafe = NO;
        for (NSString* component in components) {
            if ([component isEqualToString:@".."] || [component isEqualToString:@"~"]) {
                unsafe = YES;
                break;
            }
        }
        if (unsafe || [entryName hasPrefix:@"/"]) {
            continue;
        }

        BOOL isDirectory = [entryName hasSuffix:@"/"];
        NSString* cleanedName = [entryName stringByTrimmingCharactersInSet:
            [NSCharacterSet characterSetWithCharactersInString:@"/"]];
        NSURL* outputURL = [destinationDirectory URLByAppendingPathComponent:cleanedName];

        if (isDirectory || cleanedName.length == 0) {
            [fileManager createDirectoryAtURL:outputURL
                  withIntermediateDirectories:YES
                                   attributes:nil
                                        error:nil];
            continue;
        }

        [fileManager createDirectoryAtURL:outputURL.URLByDeletingLastPathComponent
              withIntermediateDirectories:YES
                               attributes:nil
                                    error:nil];

        // Read the local header to find where the payload starts.
        if (localHeaderOffset + 30 > length) {
            continue;
        }
        uint16_t localNameLength =
            CFSwapInt16LittleToHost(*(uint16_t*)(bytes + localHeaderOffset + 26));
        uint16_t localExtraLength =
            CFSwapInt16LittleToHost(*(uint16_t*)(bytes + localHeaderOffset + 28));
        NSUInteger payloadOffset = localHeaderOffset + 30 + localNameLength + localExtraLength;
        if (payloadOffset + compressedSize > length) {
            continue;
        }

        NSData* payload = [NSData dataWithBytes:bytes + payloadOffset
                                         length:compressedSize];
        NSData* output = nil;

        if (method == MosaicZipMethodStored) {
            output = payload;
        } else if (method == MosaicZipMethodDeflate) {
            output = [self inflate:payload expectedLength:uncompressedSize];
        }
        (void)flags;  // Data descriptor flag handled implicitly: sizes come
                      // from the central directory, which is authoritative.

        if (output != nil) {
            BOOL ok = [output writeToURL:outputURL options:0 error:error];
            if (ok) {
                [extractedPaths addObject:cleanedName];
            }
        }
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

    NSMutableData* output =
        [NSMutableData dataWithCapacity:expectedLength > 0 ? expectedLength : compressed.length * 2];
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
