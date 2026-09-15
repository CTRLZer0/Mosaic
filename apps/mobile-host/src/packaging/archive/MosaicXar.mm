/*
 * Mosaic — bounded XAR container reader.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: parses the XAR header/TOC and materializes selected regular files
 * without invoking xar(1), Installer, or another host utility.
 * Changelog:
 * - 2026-09-02 — initial PKG/XIP import backend.
 */

#import "MosaicXar.h"
#import "MosaicSecureExtraction.h"

#include <zlib.h>

static NSString* const MOSAICXarErrorDomain = @"dev.mosaic.archive.xar";
static const uint64_t kMOSAICMaxTOCSize = 64ull * 1024ull * 1024ull;
static const NSUInteger kMOSAICCopyChunk = 256 * 1024;

static NSError* MOSAICXarError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:MOSAICXarErrorDomain code:code
                            userInfo:@{NSLocalizedDescriptionKey : message}];
}

static uint16_t MOSAICReadBE16(const uint8_t* p) {
    return (uint16_t)(((uint16_t)p[0] << 8u) | p[1]);
}

static uint32_t MOSAICReadBE32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) |
           ((uint32_t)p[2] << 8u) | (uint32_t)p[3];
}

static uint64_t MOSAICReadBE64(const uint8_t* p) {
    uint64_t value = 0;
    for (NSUInteger i = 0; i < 8; ++i) value = (value << 8u) | p[i];
    return value;
}

static NSString* _Nullable MOSAICSafeArchivePath(NSString* rawPath) {
    if (rawPath.length == 0 || [rawPath hasPrefix:@"/"] || [rawPath containsString:@"\0"]) {
        return nil;
    }
    NSArray<NSString*>* components = [rawPath componentsSeparatedByString:@"/"];
    NSMutableArray<NSString*>* safe = [NSMutableArray arrayWithCapacity:components.count];
    for (NSString* component in components) {
        if (component.length == 0 || [component isEqualToString:@"."]) continue;
        if ([component isEqualToString:@".."] || [component containsString:@"/"]) return nil;
        [safe addObject:component];
    }
    return safe.count > 0 ? [NSString pathWithComponents:safe] : nil;
}

@interface MOSAICXarEntry : NSObject
@property(nonatomic, copy) NSString* path;
@property(nonatomic, copy) NSString* type;
@property(nonatomic, copy) NSString* encoding;
@property(nonatomic) uint64_t offset;
@property(nonatomic) uint64_t length;
@property(nonatomic) uint64_t size;
@property(nonatomic) BOOL hasData;
@end
@implementation MOSAICXarEntry
@end

@interface MOSAICXarTOCParser : NSObject <NSXMLParserDelegate>
@property(nonatomic, strong) NSMutableArray<MOSAICXarEntry*>* entries;
@property(nonatomic, strong) NSMutableArray<MOSAICXarEntry*>* stack;
@property(nonatomic, strong) NSMutableString* text;
@property(nonatomic, copy) NSString* element;
@property(nonatomic) NSUInteger dataDepth;
@end

@implementation MOSAICXarTOCParser

- (instancetype)init {
    if ((self = [super init])) {
        _entries = [NSMutableArray array];
        _stack = [NSMutableArray array];
        _text = [NSMutableString string];
        _element = @"";
    }
    return self;
}

- (void)parser:(NSXMLParser*)parser didStartElement:(NSString*)elementName
  namespaceURI:(NSString*)namespaceURI qualifiedName:(NSString*)qName
     attributes:(NSDictionary<NSString*, NSString*>*)attributeDict {
    (void)parser; (void)namespaceURI; (void)qName;
    self.element = elementName;
    [self.text setString:@""];
    if ([elementName isEqualToString:@"file"]) {
        [self.stack addObject:[[MOSAICXarEntry alloc] init]];
    } else if ([elementName isEqualToString:@"data"] && self.stack.count > 0) {
        self.dataDepth += 1;
        self.stack.lastObject.hasData = YES;
    } else if ([elementName isEqualToString:@"encoding"] && self.dataDepth > 0) {
        NSString* style = attributeDict[@"style"];
        if (style.length > 0) self.stack.lastObject.encoding = style;
    }
}

- (void)parser:(NSXMLParser*)parser foundCharacters:(NSString*)string {
    (void)parser;
    [self.text appendString:string];
}

- (void)parser:(NSXMLParser*)parser didEndElement:(NSString*)elementName
  namespaceURI:(NSString*)namespaceURI qualifiedName:(NSString*)qName {
    (void)parser; (void)namespaceURI; (void)qName;
    MOSAICXarEntry* current = self.stack.lastObject;
    NSString* value = [self.text stringByTrimmingCharactersInSet:
        NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (current != nil) {
        if ([elementName isEqualToString:@"name"]) current.path = value;
        else if ([elementName isEqualToString:@"type"]) current.type = value;
        else if (self.dataDepth > 0 && [elementName isEqualToString:@"offset"]) current.offset = value.longLongValue;
        else if (self.dataDepth > 0 && [elementName isEqualToString:@"length"]) current.length = value.longLongValue;
        else if (self.dataDepth > 0 && [elementName isEqualToString:@"size"]) current.size = value.longLongValue;
    }
    if ([elementName isEqualToString:@"data"] && self.dataDepth > 0) {
        self.dataDepth -= 1;
    } else if ([elementName isEqualToString:@"file"] && current != nil) {
        NSMutableArray<NSString*>* components = [NSMutableArray array];
        for (MOSAICXarEntry* entry in self.stack) {
            if (entry.path.length > 0) [components addObject:entry.path];
        }
        current.path = [components componentsJoinedByString:@"/"];
        if ([current.type isEqualToString:@"file"] && current.hasData) {
            [self.entries addObject:current];
        }
        [self.stack removeLastObject];
    }
    self.element = @"";
    [self.text setString:@""];
}

@end

static NSData* _Nullable MOSAICInflateTOC(NSData* compressed, uint64_t expected, NSError** error) {
    if (expected == 0 || expected > kMOSAICMaxTOCSize || compressed.length > UINT_MAX) {
        if (error) *error = MOSAICXarError(3, @"La table of contents XAR supera i limiti consentiti.");
        return nil;
    }
    NSMutableData* output = [NSMutableData dataWithLength:(NSUInteger)expected];
    z_stream stream{};
    stream.next_in = (Bytef*)compressed.bytes;
    stream.avail_in = (uInt)compressed.length;
    stream.next_out = (Bytef*)output.mutableBytes;
    stream.avail_out = (uInt)output.length;
    if (inflateInit(&stream) != Z_OK) {
        if (error) *error = MOSAICXarError(4, @"Impossibile inizializzare il decoder della TOC XAR.");
        return nil;
    }
    int status = inflate(&stream, Z_FINISH);
    inflateEnd(&stream);
    if (status != Z_STREAM_END || stream.total_out != expected) {
        if (error) *error = MOSAICXarError(5, @"La table of contents XAR è corrotta o incompleta.");
        return nil;
    }
    return output;
}

static BOOL MOSAICWriteAllFD(int fd, const void* bytes, NSUInteger length) {
    const uint8_t* cursor = (const uint8_t*)bytes;
    NSUInteger offset = 0;
    while (offset < length) {
        const ssize_t count = write(fd, cursor + offset, length - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return NO;
        offset += (NSUInteger)count;
    }
    return YES;
}

static BOOL MOSAICCopyStored(NSFileHandle* input, int outputFD, uint64_t length, NSError** error) {
    uint64_t remaining = length;
    @try {
        while (remaining > 0) {
            NSUInteger amount = (NSUInteger)MIN((uint64_t)kMOSAICCopyChunk, remaining);
            NSData* chunk = [input readDataOfLength:amount];
            if (chunk.length != amount || !MOSAICWriteAllFD(outputFD, chunk.bytes, chunk.length)) {
                if (error) *error = MOSAICXarError(10, @"Voce XAR troncata o errore di scrittura durante l'estrazione.");
                return NO;
            }
            remaining -= chunk.length;
        }
    } @catch (NSException* exception) {
        if (error) *error = MOSAICXarError(11, exception.reason ?: @"Errore I/O durante l'estrazione XAR.");
        return NO;
    }
    return YES;
}

static BOOL MOSAICInflateEntry(NSFileHandle* input, int outputFD,
                               uint64_t archivedLength, uint64_t expectedSize,
                               NSError** error) {
    z_stream stream{};
    if (inflateInit2(&stream, 15 + 32) != Z_OK) {
        if (error) *error = MOSAICXarError(12, @"Impossibile inizializzare il decoder gzip XAR.");
        return NO;
    }
    NSMutableData* outBuffer = [NSMutableData dataWithLength:kMOSAICCopyChunk];
    uint64_t remaining = archivedLength;
    uint64_t totalOut = 0;
    BOOL ok = YES;
    @try {
        while (remaining > 0 && ok) {
            NSUInteger amount = (NSUInteger)MIN((uint64_t)kMOSAICCopyChunk, remaining);
            NSData* chunk = [input readDataOfLength:amount];
            if (chunk.length != amount) { ok = NO; break; }
            remaining -= chunk.length;
            stream.next_in = (Bytef*)chunk.bytes;
            stream.avail_in = (uInt)chunk.length;
            while (stream.avail_in > 0) {
                stream.next_out = (Bytef*)outBuffer.mutableBytes;
                stream.avail_out = (uInt)outBuffer.length;
                int status = inflate(&stream, Z_NO_FLUSH);
                if (status != Z_OK && status != Z_STREAM_END) { ok = NO; break; }
                NSUInteger produced = outBuffer.length - stream.avail_out;
                if (produced > 0) {
                    if (!MOSAICWriteAllFD(outputFD, outBuffer.bytes, produced)) { ok = NO; break; }
                    totalOut += produced;
                }
                if (status == Z_STREAM_END) {
                    remaining = 0;
                    break;
                }
            }
        }
    } @catch (NSException* exception) {
        (void)exception;
        ok = NO;
    }
    inflateEnd(&stream);
    if (!ok || (expectedSize > 0 && totalOut != expectedSize)) {
        if (error) *error = MOSAICXarError(13, @"Voce XAR compressa corrotta o di dimensione non valida.");
        return NO;
    }
    return YES;
}

@implementation MOSAICXar

+ (NSArray<NSString*>*)extractArchiveAtURL:(NSURL*)archiveURL
                               toDirectory:(NSURL*)destinationDirectory
                        selectingBasenames:(NSSet<NSString*>*)basenames
                                     error:(NSError**)error {
    NSNumber* fileSizeNumber = nil;
    if (![archiveURL getResourceValue:&fileSizeNumber forKey:NSURLFileSizeKey error:error]) return nil;
    uint64_t fileSize = fileSizeNumber.unsignedLongLongValue;
    if (fileSize < 28) {
        if (error) *error = MOSAICXarError(1, @"Il file è troppo piccolo per essere un archivio XAR.");
        return nil;
    }

    NSFileHandle* input = [NSFileHandle fileHandleForReadingFromURL:archiveURL error:error];
    if (input == nil) return nil;
    @try {
        NSData* header = [input readDataOfLength:28];
        const uint8_t* bytes = (const uint8_t*)header.bytes;
        if (header.length != 28 || MOSAICReadBE32(bytes) != 0x78617221u) {
            if (error) *error = MOSAICXarError(2, @"Magic XAR non valido.");
            return nil;
        }
        uint16_t headerSize = MOSAICReadBE16(bytes + 4);
        uint16_t version = MOSAICReadBE16(bytes + 6);
        uint64_t tocCompressed = MOSAICReadBE64(bytes + 8);
        uint64_t tocExpanded = MOSAICReadBE64(bytes + 16);
        if (version != 1 && version != 0) {
            if (error) *error = MOSAICXarError(6, @"Versione XAR non supportata.");
            return nil;
        }
        if (headerSize < 28 || tocCompressed == 0 || tocCompressed > kMOSAICMaxTOCSize ||
            tocExpanded > kMOSAICMaxTOCSize || headerSize > fileSize ||
            tocCompressed > fileSize - headerSize) {
            if (error) *error = MOSAICXarError(7, @"Header XAR non valido o fuori dai limiti del file.");
            return nil;
        }
        [input seekToFileOffset:headerSize];
        NSData* compressedTOC = [input readDataOfLength:(NSUInteger)tocCompressed];
        if (compressedTOC.length != tocCompressed) {
            if (error) *error = MOSAICXarError(8, @"Table of contents XAR troncata.");
            return nil;
        }
        NSData* toc = MOSAICInflateTOC(compressedTOC, tocExpanded, error);
        if (toc == nil) return nil;
        MOSAICXarTOCParser* delegate = [[MOSAICXarTOCParser alloc] init];
        NSXMLParser* parser = [[NSXMLParser alloc] initWithData:toc];
        parser.delegate = delegate;
        parser.shouldResolveExternalEntities = NO;
        if (![parser parse]) {
            if (error) *error = parser.parserError ?: MOSAICXarError(9, @"TOC XML XAR non valida.");
            return nil;
        }

        if (![NSFileManager.defaultManager createDirectoryAtURL:destinationDirectory
                                      withIntermediateDirectories:YES attributes:nil error:error]) {
            return nil;
        }
        int extractionRoot = MOSAICOpenExtractionRoot(destinationDirectory);
        if (extractionRoot < 0) {
            if (error) *error = MOSAICXarError(16, @"Destination XAR non sicura.");
            return nil;
        }
        close(extractionRoot);
        uint64_t heapOffset = (uint64_t)headerSize + tocCompressed;
        NSMutableArray<NSString*>* extracted = [NSMutableArray array];
        for (MOSAICXarEntry* entry in delegate.entries) {
            NSString* safePath = MOSAICSafeArchivePath(entry.path);
            if (safePath == nil) continue;
            if (basenames != nil && ![basenames containsObject:safePath.lastPathComponent]) continue;
            if (entry.offset > UINT64_MAX - heapOffset) {
                if (error) *error = MOSAICXarError(14, @"Offset XAR in overflow.");
                return nil;
            }
            uint64_t absoluteOffset = heapOffset + entry.offset;
            if (absoluteOffset > fileSize || entry.length > fileSize - absoluteOffset) {
                if (error) *error = MOSAICXarError(15, @"Voce XAR fuori dai limiti del file.");
                return nil;
            }
            int outputFD = MOSAICSecureCreateExtractionFile(destinationDirectory, safePath, 0600);
            if (outputFD < 0) {
                if (error) *error = MOSAICXarError(16, @"Impossibile creare una voce XAR in sicurezza.");
                return nil;
            }
            [input seekToFileOffset:absoluteOffset];
            NSString* encoding = entry.encoding.lowercaseString;
            BOOL ok = NO;
            if (encoding.length == 0 || [encoding isEqualToString:@"application/octet-stream"]) {
                ok = MOSAICCopyStored(input, outputFD, entry.length, error);
            } else if ([encoding isEqualToString:@"application/x-gzip"] ||
                       [encoding isEqualToString:@"application/gzip"]) {
                ok = MOSAICInflateEntry(input, outputFD, entry.length, entry.size, error);
            } else {
                if (error) *error = MOSAICXarError(17,
                    [NSString stringWithFormat:@"Compressione XAR non supportata: %@.", encoding]);
            }
            if (ok && fsync(outputFD) != 0) ok = NO;
            if (close(outputFD) != 0) ok = NO;
            if (!ok) return nil;
            [extracted addObject:safePath];
        }
        return [extracted copy];
    } @catch (NSException* exception) {
        if (error) *error = MOSAICXarError(18, exception.reason ?: @"Errore durante la lettura XAR.");
        return nil;
    } @finally {
        [input closeFile];
    }
}

@end
