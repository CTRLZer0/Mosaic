/*
 * Mosaic — Apple installer payload decoder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded Apple block-compression/gzip decoding and traversal-safe
 * newc CPIO extraction. Installer scripts are intentionally not interpreted
 * or executed.
 * Changelog:
 * - 2026-09-02 — support pbzx/pbzz/pbz4/pbze block-compression streams.
 * - 2026-09-02 — initial implementation.
 */

#import "MosaicPayload.h"
#import "MosaicSecureExtraction.h"

#include <compression.h>

#include <zlib.h>

static NSString* const MOSAICPayloadErrorDomain = @"dev.mosaic.archive.payload";
static const NSUInteger kMOSAICPayloadChunk = 256 * 1024;
static const uint64_t kMOSAICMaxBlockSize = 64ull * 1024ull * 1024ull;
static const uint64_t kMOSAICMaxCompressedBlock = 96ull * 1024ull * 1024ull;
static const uint64_t kMOSAICMaxSymlinkTarget = 64ull * 1024ull;

static NSError* MOSAICPayloadError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:MOSAICPayloadErrorDomain code:code
                            userInfo:@{NSLocalizedDescriptionKey : message}];
}

static uint64_t MOSAICPayloadBE64(const uint8_t* p) {
    uint64_t value = 0;
    for (NSUInteger i = 0; i < 8; ++i) value = (value << 8u) | p[i];
    return value;
}

static NSData* _Nullable MOSAICReadExact(NSFileHandle* handle, NSUInteger count) {
    NSData* data = [handle readDataOfLength:count];
    return data.length == count ? data : nil;
}

static BOOL MOSAICPrepareOutput(NSURL* url, NSFileHandle* _Nullable * handle, NSError** error) {
    NSFileManager* fm = NSFileManager.defaultManager;
    if (![fm createDirectoryAtURL:url.URLByDeletingLastPathComponent
       withIntermediateDirectories:YES attributes:nil error:error]) return NO;
    [fm removeItemAtURL:url error:nil];
    if (![fm createFileAtPath:url.path contents:nil attributes:nil]) {
        if (error) *error = MOSAICPayloadError(1, @"Impossibile creare il file di staging del payload.");
        return NO;
    }
    NSFileHandle* result = [NSFileHandle fileHandleForWritingToURL:url error:error];
    if (result == nil) return NO;
    *handle = result;
    return YES;
}

static BOOL MOSAICCopyFile(NSFileHandle* input, NSFileHandle* output, NSError** error) {
    @try {
        for (;;) {
            NSData* chunk = [input readDataOfLength:kMOSAICPayloadChunk];
            if (chunk.length == 0) break;
            [output writeData:chunk];
        }
        return YES;
    } @catch (NSException* exception) {
        if (error) *error = MOSAICPayloadError(2, exception.reason ?: @"Errore I/O nel payload.");
        return NO;
    }
}

static BOOL MOSAICGunzip(NSFileHandle* input, NSFileHandle* output, NSError** error) {
    z_stream stream{};
    if (inflateInit2(&stream, 15 + 32) != Z_OK) {
        if (error) *error = MOSAICPayloadError(3, @"Impossibile inizializzare il decoder gzip.");
        return NO;
    }
    NSMutableData* outBuffer = [NSMutableData dataWithLength:kMOSAICPayloadChunk];
    BOOL done = NO;
    BOOL ok = YES;
    @try {
        while (!done && ok) {
            NSData* chunk = [input readDataOfLength:kMOSAICPayloadChunk];
            if (chunk.length == 0) { ok = NO; break; }
            stream.next_in = (Bytef*)chunk.bytes;
            stream.avail_in = (uInt)chunk.length;
            while (stream.avail_in > 0) {
                stream.next_out = (Bytef*)outBuffer.mutableBytes;
                stream.avail_out = (uInt)outBuffer.length;
                int status = inflate(&stream, Z_NO_FLUSH);
                if (status != Z_OK && status != Z_STREAM_END) { ok = NO; break; }
                NSUInteger produced = outBuffer.length - stream.avail_out;
                if (produced > 0) {
                    [output writeData:[NSData dataWithBytes:outBuffer.bytes length:produced]];
                }
                if (status == Z_STREAM_END) { done = YES; break; }
            }
        }
    } @catch (NSException* exception) {
        (void)exception;
        ok = NO;
    }
    inflateEnd(&stream);
    if (!ok || !done) {
        if (error) *error = MOSAICPayloadError(4, @"Payload gzip troncato o non valido.");
        return NO;
    }
    return YES;
}

static BOOL MOSAICDecodeBlockCompression(NSFileHandle* input,
                                         NSFileHandle* output,
                                         compression_algorithm algorithm,
                                         NSString* codecName,
                                         NSError** error) {
    NSData* blockSizeData = MOSAICReadExact(input, 8);
    if (blockSizeData == nil) {
        if (error) *error = MOSAICPayloadError(5, @"Header block-compression troncato.");
        return NO;
    }
    uint64_t blockSize = MOSAICPayloadBE64((const uint8_t*)blockSizeData.bytes);
    if (blockSize == 0 || blockSize > kMOSAICMaxBlockSize) {
        if (error) *error = MOSAICPayloadError(6,
            @"Dimensione blocco Apple block-compression fuori dai limiti consentiti.");
        return NO;
    }

    @try {
        for (;;) {
            NSData* sizes = [input readDataOfLength:16];
            if (sizes.length == 0) break;
            if (sizes.length != 16) {
                if (error) *error = MOSAICPayloadError(7,
                    @"Header di blocco Apple block-compression troncato.");
                return NO;
            }
            const uint8_t* p = (const uint8_t*)sizes.bytes;
            uint64_t uncompressedSize = MOSAICPayloadBE64(p);
            uint64_t compressedSize = MOSAICPayloadBE64(p + 8);
            if (uncompressedSize == 0 || uncompressedSize > blockSize ||
                uncompressedSize > kMOSAICMaxBlockSize || compressedSize == 0 ||
                compressedSize > kMOSAICMaxCompressedBlock || compressedSize > NSUIntegerMax) {
                if (error) *error = MOSAICPayloadError(8,
                    @"Dimensioni del blocco Apple block-compression non valide.");
                return NO;
            }
            NSData* encoded = MOSAICReadExact(input, (NSUInteger)compressedSize);
            if (encoded == nil) {
                if (error) *error = MOSAICPayloadError(9,
                    @"Blocco Apple block-compression troncato.");
                return NO;
            }
            if (compressedSize == uncompressedSize) {
                [output writeData:encoded];
                continue;
            }
            NSMutableData* decoded = [NSMutableData dataWithLength:(NSUInteger)uncompressedSize];
            size_t written = compression_decode_buffer(
                (uint8_t*)decoded.mutableBytes, decoded.length,
                (const uint8_t*)encoded.bytes, encoded.length, NULL, algorithm);
            if (written != uncompressedSize) {
                if (error) *error = MOSAICPayloadError(10,
                    [NSString stringWithFormat:@"Blocco %@ non valido o troncato.", codecName]);
                return NO;
            }
            [output writeData:decoded];
        }
        return YES;
    } @catch (NSException* exception) {
        if (error) *error = MOSAICPayloadError(11,
            exception.reason ?: @"Errore durante la decodifica block-compression.");
        return NO;
    }
}

static BOOL MOSAICBlockCompressionAlgorithm(uint8_t marker,
                                            compression_algorithm* algorithm,
                                            NSString* _Nullable * codecName) {
    switch (marker) {
        case 'x':
            *algorithm = COMPRESSION_LZMA;
            if (codecName) *codecName = @"LZMA2/XZ";
            return YES;
        case 'z':
            *algorithm = COMPRESSION_ZLIB;
            if (codecName) *codecName = @"zlib";
            return YES;
        case '4':
            *algorithm = COMPRESSION_LZ4;
            if (codecName) *codecName = @"LZ4";
            return YES;
        case 'e':
            *algorithm = COMPRESSION_LZFSE;
            if (codecName) *codecName = @"LZFSE";
            return YES;
        default:
            return NO;
    }
}

static BOOL MOSAICParseHex8(const uint8_t* bytes, uint32_t* value) {
    uint32_t result = 0;
    for (NSUInteger i = 0; i < 8; ++i) {
        uint8_t c = bytes[i];
        uint8_t digit = 0;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        else return NO;
        result = (result << 4u) | digit;
    }
    *value = result;
    return YES;
}

static NSString* _Nullable MOSAICSafeCPIOPath(NSString* rawPath) {
    if (rawPath.length == 0 || [rawPath hasPrefix:@"/"] || [rawPath containsString:@"\0"]) return nil;
    NSMutableArray<NSString*>* components = [NSMutableArray array];
    for (NSString* component in [rawPath componentsSeparatedByString:@"/"]) {
        if (component.length == 0 || [component isEqualToString:@"."]) continue;
        if ([component isEqualToString:@".."]) return nil;
        [components addObject:component];
    }
    return components.count > 0 ? [NSString pathWithComponents:components] : nil;
}

static BOOL MOSAICSymlinkTargetStaysInside(NSString* linkPath, NSString* target) {
    if (target.length == 0 || [target hasPrefix:@"/"] || [target containsString:@"\0"]) return NO;
    NSMutableArray<NSString*>* stack = [NSMutableArray arrayWithArray:
        [linkPath.stringByDeletingLastPathComponent componentsSeparatedByString:@"/"]];
    [stack removeObject:@""];
    for (NSString* component in [target componentsSeparatedByString:@"/"]) {
        if (component.length == 0 || [component isEqualToString:@"."]) continue;
        if ([component isEqualToString:@".."]) {
            if (stack.count == 0) return NO;
            [stack removeLastObject];
        } else {
            [stack addObject:component];
        }
    }
    return YES;
}

static BOOL MOSAICSkipPadding(NSFileHandle* input, uint64_t logicalOffset, NSError** error) {
    NSUInteger padding = (NSUInteger)((4u - (logicalOffset & 3u)) & 3u);
    if (padding == 0) return YES;
    if (MOSAICReadExact(input, padding) == nil) {
        if (error) *error = MOSAICPayloadError(20, @"Padding CPIO troncato.");
        return NO;
    }
    return YES;
}

@implementation MOSAICPayload

+ (BOOL)decodePayloadAtURL:(NSURL*)payloadURL toCPIOURL:(NSURL*)cpioURL error:(NSError**)error {
    NSFileHandle* input = [NSFileHandle fileHandleForReadingFromURL:payloadURL error:error];
    if (input == nil) return NO;
    NSFileHandle* output = nil;
    if (!MOSAICPrepareOutput(cpioURL, &output, error)) {
        [input closeFile];
        return NO;
    }
    BOOL ok = NO;
    @try {
        NSData* magic = [input readDataOfLength:6];
        [input seekToFileOffset:0];
        const uint8_t* p = (const uint8_t*)magic.bytes;
        if (magic.length >= 6 && memcmp(p, "070701", 6) == 0) {
            ok = MOSAICCopyFile(input, output, error);
        } else if (magic.length >= 6 && memcmp(p, "070702", 6) == 0) {
            ok = MOSAICCopyFile(input, output, error);
        } else if (magic.length >= 2 && p[0] == 0x1f && p[1] == 0x8b) {
            ok = MOSAICGunzip(input, output, error);
        } else if (magic.length >= 4 && p[0] == 'p' && p[1] == 'b' && p[2] == 'z') {
            compression_algorithm algorithm = COMPRESSION_LZMA;
            NSString* codecName = nil;
            if (!MOSAICBlockCompressionAlgorithm(p[3], &algorithm, &codecName)) {
                if (error) *error = MOSAICPayloadError(12,
                    [NSString stringWithFormat:@"Codec Apple block-compression sconosciuto: 0x%02x.", p[3]]);
            } else {
                [input seekToFileOffset:4];
                ok = MOSAICDecodeBlockCompression(input, output, algorithm, codecName, error);
            }
        } else {
            if (error) *error = MOSAICPayloadError(13,
                @"Formato Payload non riconosciuto: attesi CPIO, gzip o Apple block-compression.");
        }
    } @finally {
        [input closeFile];
        [output closeFile];
        if (!ok) [NSFileManager.defaultManager removeItemAtURL:cpioURL error:nil];
    }
    return ok;
}

+ (BOOL)extractCPIOAtURL:(NSURL*)cpioURL toDirectory:(NSURL*)destinationDirectory error:(NSError**)error {
    NSFileManager* fm = NSFileManager.defaultManager;
    if (![fm createDirectoryAtURL:destinationDirectory withIntermediateDirectories:YES
                        attributes:nil error:error]) return NO;
    int rootFD = MOSAICOpenExtractionRoot(destinationDirectory);
    if (rootFD < 0) {
        if (error) *error = MOSAICPayloadError(33, @"Destination CPIO non sicura.");
        return NO;
    }
    close(rootFD);
    NSFileHandle* input = [NSFileHandle fileHandleForReadingFromURL:cpioURL error:error];
    if (input == nil) return NO;

    NSMutableArray<NSDictionary*>* symlinks = [NSMutableArray array];
    NSMutableArray<NSDictionary*>* directoryModes = [NSMutableArray array];
    NSMutableArray<NSDictionary*>* deferredHardlinks = [NSMutableArray array];
    NSMutableDictionary<NSNumber*, NSString*>* hardlinkSources = [NSMutableDictionary dictionary];
    uint64_t logicalOffset = 0;
    BOOL ok = YES;

    @try {
        for (;;) {
            NSData* header = MOSAICReadExact(input, 110);
            if (header == nil) { ok = NO; if (error) *error = MOSAICPayloadError(21, @"Header CPIO troncato."); break; }
            logicalOffset += 110;
            const uint8_t* h = (const uint8_t*)header.bytes;
            if (memcmp(h, "070701", 6) != 0 && memcmp(h, "070702", 6) != 0) {
                ok = NO; if (error) *error = MOSAICPayloadError(22, @"Magic CPIO newc/crc non valido."); break;
            }
            uint32_t fields[13]{};
            BOOL parsed = YES;
            for (NSUInteger i = 0; i < 13; ++i) {
                if (!MOSAICParseHex8(h + 6 + i * 8, &fields[i])) { parsed = NO; break; }
            }
            if (!parsed || fields[11] == 0 || fields[11] > 1024u * 1024u) {
                ok = NO; if (error) *error = MOSAICPayloadError(23, @"Campi CPIO non validi."); break;
            }
            const uint32_t inode = fields[0];
            const uint32_t mode = fields[1];
            const uint32_t nlink = fields[4];
            const uint64_t fileSize = fields[6];
            const uint32_t nameSize = fields[11];
            NSData* nameData = MOSAICReadExact(input, nameSize);
            if (nameData == nil || ((const uint8_t*)nameData.bytes)[nameSize - 1] != 0) {
                ok = NO; if (error) *error = MOSAICPayloadError(24, @"Nome CPIO troncato o non terminato."); break;
            }
            logicalOffset += nameSize;
            NSString* rawName = [[NSString alloc] initWithBytes:nameData.bytes length:nameSize - 1
                                                       encoding:NSUTF8StringEncoding];
            if (rawName == nil) { ok = NO; if (error) *error = MOSAICPayloadError(25, @"Nome CPIO non UTF-8."); break; }
            if (!MOSAICSkipPadding(input, logicalOffset, error)) { ok = NO; break; }
            logicalOffset = (logicalOffset + 3u) & ~3ull;
            if ([rawName isEqualToString:@"TRAILER!!!"]) break;

            NSString* safePath = MOSAICSafeCPIOPath(rawName);
            if (safePath == nil) {
                ok = NO; if (error) *error = MOSAICPayloadError(26, @"Il CPIO contiene un percorso non sicuro."); break;
            }
            const uint32_t type = mode & 0170000u;
            if (type == 0040000u) {
                if (fileSize != 0) {
                    ok = NO;
                    if (error) *error = MOSAICPayloadError(35, @"Directory CPIO con payload dati non valido.");
                    break;
                }
                if (!MOSAICSecureEnsureExtractionDirectory(destinationDirectory, safePath)) {
                    ok = NO; if (error) *error = MOSAICPayloadError(34, @"Directory CPIO non sicura."); break;
                }
                [directoryModes addObject:@{ @"path" : safePath, @"mode" : @(mode & 07777u) }];
            } else if (type == 0100000u) {
                const BOOL hardlinkOnly = nlink > 1 && fileSize == 0;
                if (hardlinkOnly) {
                    [deferredHardlinks addObject:@{ @"path" : safePath, @"inode" : @(inode) }];
                } else {
                    int fd = MOSAICSecureCreateExtractionFile(destinationDirectory, safePath, 0600);
                    if (fd < 0) { ok = NO; if (error) *error = MOSAICPayloadError(27, @"Impossibile creare un file CPIO in sicurezza."); break; }
                    uint64_t remaining = fileSize;
                    while (remaining > 0) {
                        const NSUInteger amount = (NSUInteger)MIN((uint64_t)kMOSAICPayloadChunk, remaining);
                        NSData* chunk = MOSAICReadExact(input, amount);
                        if (chunk == nil) { ok = NO; if (error) *error = MOSAICPayloadError(28, @"Dati file CPIO troncati."); break; }
                        const uint8_t* bytes = (const uint8_t*)chunk.bytes;
                        NSUInteger offset = 0;
                        while (offset < chunk.length) {
                            const ssize_t count = write(fd, bytes + offset, chunk.length - offset);
                            if (count < 0 && errno == EINTR) continue;
                            if (count <= 0) { ok = NO; break; }
                            offset += (NSUInteger)count;
                        }
                        if (!ok) break;
                        remaining -= chunk.length;
                    }
                    if (ok && fsync(fd) != 0) ok = NO;
                    if (close(fd) != 0) ok = NO;
                    if (!ok) break;
                    if (!MOSAICSecureSetExtractionMode(destinationDirectory, safePath, (mode_t)(mode & 07777u), NO)) { ok = NO; break; }
                    if (nlink > 1) hardlinkSources[@(inode)] = safePath;
                }
            } else if (type == 0120000u) {
                if (fileSize > kMOSAICMaxSymlinkTarget || fileSize > NSUIntegerMax) {
                    ok = NO; if (error) *error = MOSAICPayloadError(29, @"Target symlink CPIO troppo grande."); break;
                }
                NSData* targetData = MOSAICReadExact(input, (NSUInteger)fileSize);
                if (targetData == nil) { ok = NO; break; }
                NSString* target = [[NSString alloc] initWithData:targetData encoding:NSUTF8StringEncoding];
                if (target == nil || !MOSAICSymlinkTargetStaysInside(safePath, target)) {
                    ok = NO; if (error) *error = MOSAICPayloadError(30, @"Symlink CPIO che esce dallo staging rifiutato."); break;
                }
                [symlinks addObject:@{ @"path" : safePath, @"target" : target }];
            } else {
                uint64_t remaining = fileSize;
                while (remaining > 0) {
                    const NSUInteger amount = (NSUInteger)MIN((uint64_t)kMOSAICPayloadChunk, remaining);
                    if (MOSAICReadExact(input, amount) == nil) { ok = NO; break; }
                    remaining -= amount;
                }
                if (!ok) break;
            }
            logicalOffset += fileSize;
            if (!MOSAICSkipPadding(input, logicalOffset, error)) { ok = NO; break; }
            logicalOffset = (logicalOffset + 3u) & ~3ull;
        }

        if (ok) {
            for (NSDictionary* item in deferredHardlinks) {
                NSString* source = hardlinkSources[item[@"inode"]];
                NSString* destination = item[@"path"];
                if (source.length == 0 || !MOSAICSecureLinkExtractionFile(destinationDirectory, source, destination)) {
                    if (error) *error = MOSAICPayloadError(31, @"Hardlink CPIO non sicuro o senza sorgente.");
                    ok = NO; break;
                }
            }
        }
        if (ok) {
            for (NSDictionary* item in symlinks) {
                if (!MOSAICSecureCreateExtractionSymlink(destinationDirectory, item[@"path"], item[@"target"])) {
                    ok = NO; break;
                }
            }
        }
        if (ok) {
            for (NSDictionary* item in directoryModes.reverseObjectEnumerator) {
                if (!MOSAICSecureSetExtractionMode(destinationDirectory, item[@"path"],
                                                   (mode_t)[item[@"mode"] unsignedIntValue], YES)) {
                    ok = NO; break;
                }
            }
        }
    } @catch (NSException* exception) {
        ok = NO;
        if (error) *error = MOSAICPayloadError(32, exception.reason ?: @"Errore durante l'estrazione CPIO.");
    } @finally {
        [input closeFile];
    }
    return ok;
}

@end
