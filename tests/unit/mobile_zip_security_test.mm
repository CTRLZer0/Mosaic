#import <Foundation/Foundation.h>
#import "MosaicZip.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <unistd.h>

extern "C" NSString* MOSAICLocalizedString(NSString* key) { return key; }

static void appendU16(NSMutableData* data, uint16_t value) {
    uint16_t little = CFSwapInt16HostToLittle(value);
    [data appendBytes:&little length:sizeof(little)];
}

static void appendU32(NSMutableData* data, uint32_t value) {
    uint32_t little = CFSwapInt32HostToLittle(value);
    [data appendBytes:&little length:sizeof(little)];
}

static NSData* storedZip(NSString* name, NSData* payload, NSUInteger* centralOffsetOut) {
    NSData* nameData = [name dataUsingEncoding:NSUTF8StringEncoding];
    NSMutableData* data = [NSMutableData data];
    appendU32(data, 0x04034b50u); appendU16(data, 20); appendU16(data, 0);
    appendU16(data, 0); appendU16(data, 0); appendU16(data, 0); appendU32(data, 0);
    appendU32(data, (uint32_t)payload.length); appendU32(data, (uint32_t)payload.length);
    appendU16(data, (uint16_t)nameData.length); appendU16(data, 0);
    [data appendData:nameData]; [data appendData:payload];
    const NSUInteger centralOffset = data.length;
    if (centralOffsetOut != nullptr) *centralOffsetOut = centralOffset;
    appendU32(data, 0x02014b50u); appendU16(data, 20); appendU16(data, 20);
    appendU16(data, 0); appendU16(data, 0); appendU16(data, 0); appendU16(data, 0);
    appendU32(data, 0); appendU32(data, (uint32_t)payload.length);
    appendU32(data, (uint32_t)payload.length); appendU16(data, (uint16_t)nameData.length);
    appendU16(data, 0); appendU16(data, 0); appendU16(data, 0); appendU16(data, 0);
    appendU32(data, 0); appendU32(data, 0); [data appendData:nameData];
    const NSUInteger centralSize = data.length - centralOffset;
    appendU32(data, 0x06054b50u); appendU16(data, 0); appendU16(data, 0);
    appendU16(data, 1); appendU16(data, 1); appendU32(data, (uint32_t)centralSize);
    appendU32(data, (uint32_t)centralOffset); appendU16(data, 0);
    return data;
}

static NSURL* writeArchive(NSString* path, NSData* data) {
    [data writeToFile:path atomically:YES];
    return [NSURL fileURLWithPath:path];
}

int main() {
    @autoreleasepool {
        NSFileManager* fm = NSFileManager.defaultManager;
        NSString* root = @"/tmp/mosaic-mobile-zip-security";
        [fm removeItemAtPath:root error:nil];
        assert([fm createDirectoryAtPath:root withIntermediateDirectories:YES attributes:nil error:nil]);
        NSData* payload = [@"owned-by-zip" dataUsingEncoding:NSUTF8StringEncoding];
        NSUInteger centralOffset = 0;
        NSData* archive = storedZip(@"link/owned.txt", payload, &centralOffset);
        NSURL* archiveURL = writeArchive([root stringByAppendingPathComponent:@"archive.zip"], archive);

        NSString* destination = [root stringByAppendingPathComponent:@"destination"];
        NSString* victim = [root stringByAppendingPathComponent:@"victim"];
        assert([fm createDirectoryAtPath:destination withIntermediateDirectories:YES attributes:nil error:nil]);
        assert([fm createDirectoryAtPath:victim withIntermediateDirectories:YES attributes:nil error:nil]);
        NSString* link = [destination stringByAppendingPathComponent:@"link"];
        assert(symlink(victim.fileSystemRepresentation, link.fileSystemRepresentation) == 0);
        NSError* error = nil;
        NSArray* extracted = [MosaicZip extractArchiveAtURL:archiveURL
            toDirectory:[NSURL fileURLWithPath:destination isDirectory:YES] error:&error];
        assert(extracted == nil);
        assert(![fm fileExistsAtPath:[victim stringByAppendingPathComponent:@"owned.txt"]]);

        NSString* cleanDestination = [root stringByAppendingPathComponent:@"clean"];
        assert([fm createDirectoryAtPath:cleanDestination withIntermediateDirectories:YES attributes:nil error:nil]);
        error = nil;
        extracted = [MosaicZip extractArchiveAtURL:archiveURL
            toDirectory:[NSURL fileURLWithPath:cleanDestination isDirectory:YES] error:&error];
        assert(extracted.count == 1);
        NSData* recovered = [NSData dataWithContentsOfFile:
            [cleanDestination stringByAppendingPathComponent:@"link/owned.txt"]];
        assert([recovered isEqualToData:payload]);
        NSMutableData* malformed = [archive mutableCopy];
        uint16_t oversizedName = CFSwapInt16HostToLittle(UINT16_MAX);
        [malformed replaceBytesInRange:NSMakeRange(centralOffset + 28, sizeof(oversizedName))
                             withBytes:&oversizedName];
        NSURL* malformedURL = writeArchive([root stringByAppendingPathComponent:@"malformed.zip"], malformed);
        NSString* malformedDestination = [root stringByAppendingPathComponent:@"malformed"];
        assert([fm createDirectoryAtPath:malformedDestination withIntermediateDirectories:YES attributes:nil error:nil]);
        error = nil;
        extracted = [MosaicZip extractArchiveAtURL:malformedURL
            toDirectory:[NSURL fileURLWithPath:malformedDestination isDirectory:YES] error:&error];
        assert(extracted == nil);

        [fm removeItemAtPath:root error:nil];
        std::cout << "mobile ZIP security contracts passed\n";
        return 0;
    }
}
