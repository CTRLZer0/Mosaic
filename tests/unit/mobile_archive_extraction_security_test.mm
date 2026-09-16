#import <Foundation/Foundation.h>
#import <zlib.h>

#import "MosaicPayload.h"
#import "MosaicXar.h"

static void Require(BOOL condition, NSString* message) {
    if (condition) return;
    fprintf(stderr, "%s\n", message.UTF8String ?: "archive security contract failed");
    abort();
}

static void AppendPadding4(NSMutableData* data) {
    const uint8_t zero = 0;
    while ((data.length & 3u) != 0) [data appendBytes:&zero length:1];
}

static void AppendCPIOEntry(NSMutableData* archive, NSString* name,
                            uint32_t inode, uint32_t mode, uint32_t nlink,
                            NSData* payload) {
    NSData* nameBytes = [name dataUsingEncoding:NSUTF8StringEncoding];
    uint32_t fields[13] = { inode, mode, 0, 0, nlink, 0,
        (uint32_t)payload.length, 0, 0, 0, 0,
        (uint32_t)nameBytes.length + 1, 0 };
    NSMutableString* header = [NSMutableString stringWithString:@"070701"];
    for (NSUInteger i = 0; i < 13; ++i) [header appendFormat:@"%08x", fields[i]];
    NSData* headerBytes = [header dataUsingEncoding:NSASCIIStringEncoding];
    Require(headerBytes.length == 110, @"invalid generated CPIO header");
    [archive appendData:headerBytes];
    [archive appendData:nameBytes];
    const uint8_t nul = 0;
    [archive appendBytes:&nul length:1];
    AppendPadding4(archive);
    [archive appendData:payload];
    AppendPadding4(archive);
}

static NSData* MakeCPIOWithDirectoryPayload(void) {
    NSMutableData* archive = [NSMutableData data];
    AppendCPIOEntry(archive, @"dir", 10, 0040755, 1,
                    [@"unexpected-directory-data" dataUsingEncoding:NSUTF8StringEncoding]);
    AppendCPIOEntry(archive, @"TRAILER!!!", 11, 0, 1, [NSData data]);
    return archive;
}

static NSData* MakeCPIO(void) {
    NSMutableData* archive = [NSMutableData data];
    NSData* payload = [@"PWN!" dataUsingEncoding:NSUTF8StringEncoding];
    AppendCPIOEntry(archive, @"link/owned.txt", 1, 0100644, 1, payload);
    AppendCPIOEntry(archive, @"TRAILER!!!", 2, 0, 1, [NSData data]);
    return archive;
}

static void AppendBE16(NSMutableData* data, uint16_t value) {
    uint8_t bytes[2] = { (uint8_t)(value >> 8), (uint8_t)value };
    [data appendBytes:bytes length:sizeof(bytes)];
}
static void AppendBE32(NSMutableData* data, uint32_t value) {
    uint8_t bytes[4] = { (uint8_t)(value >> 24), (uint8_t)(value >> 16),
        (uint8_t)(value >> 8), (uint8_t)value };
    [data appendBytes:bytes length:sizeof(bytes)];
}
static void AppendBE64(NSMutableData* data, uint64_t value) {
    uint8_t bytes[8];
    for (int i = 7; i >= 0; --i) { bytes[i] = (uint8_t)value; value >>= 8; }
    [data appendBytes:bytes length:sizeof(bytes)];
}
static NSData* MakeXAR(void) {
    NSString* xml = @"<?xml version=\"1.0\"?><xar><toc><file><name>link</name>"
        "<type>directory</type><file><name>owned.txt</name><type>file</type>"
        "<data><offset>0</offset><length>4</length><size>4</size>"
        "<encoding style=\"application/octet-stream\"/></data></file></file></toc></xar>";
    NSData* toc = [xml dataUsingEncoding:NSUTF8StringEncoding];
    uLongf compressedLength = compressBound((uLong)toc.length);
    NSMutableData* compressed = [NSMutableData dataWithLength:compressedLength];
    int status = compress2((Bytef*)compressed.mutableBytes, &compressedLength,
                           (const Bytef*)toc.bytes, (uLong)toc.length, Z_BEST_SPEED);
    Require(status == Z_OK, @"cannot generate XAR TOC");
    compressed.length = compressedLength;

    NSMutableData* archive = [NSMutableData data];
    AppendBE32(archive, 0x78617221u);
    AppendBE16(archive, 28);
    AppendBE16(archive, 1);
    AppendBE64(archive, compressed.length);
    AppendBE64(archive, toc.length);
    AppendBE32(archive, 0);
    [archive appendData:compressed];
    [archive appendData:[@"PWN!" dataUsingEncoding:NSUTF8StringEncoding]];
    return archive;
}

static void PrepareEscapeTree(NSURL* base, NSURL** destinationOut, NSURL** victimOut) {
    NSFileManager* fm = NSFileManager.defaultManager;
    [fm removeItemAtURL:base error:nil];
    Require([fm createDirectoryAtURL:base withIntermediateDirectories:YES attributes:nil error:nil],
            @"cannot create archive test root");
    NSURL* destination = [base URLByAppendingPathComponent:@"dest" isDirectory:YES];
    NSURL* victim = [base URLByAppendingPathComponent:@"victim" isDirectory:YES];
    Require([fm createDirectoryAtURL:destination withIntermediateDirectories:YES attributes:nil error:nil],
            @"cannot create destination");
    Require([fm createDirectoryAtURL:victim withIntermediateDirectories:YES attributes:nil error:nil],
            @"cannot create victim");
    NSURL* link = [destination URLByAppendingPathComponent:@"link"];
    Require([fm createSymbolicLinkAtPath:link.path withDestinationPath:victim.path error:nil],
            @"cannot create destination symlink");
    *destinationOut = destination;
    *victimOut = victim;
}

int main(void) {
    @autoreleasepool {
        NSFileManager* fm = NSFileManager.defaultManager;
        NSURL* cpioURL = [NSURL fileURLWithPath:@"/tmp/mosaic-security.cpio"];
        NSURL* xarURL = [NSURL fileURLWithPath:@"/tmp/mosaic-security.xar"];
        Require([MakeCPIO() writeToURL:cpioURL atomically:YES], @"cannot write CPIO fixture");
        NSURL* malformedDirectoryCPIO = [NSURL fileURLWithPath:@"/tmp/mosaic-directory-payload.cpio"];
        Require([MakeCPIOWithDirectoryPayload() writeToURL:malformedDirectoryCPIO atomically:YES],
                @"cannot write malformed directory CPIO fixture");
        Require([MakeXAR() writeToURL:xarURL atomically:YES], @"cannot write XAR fixture");

        NSURL* destination = nil;
        NSURL* victim = nil;
        PrepareEscapeTree([NSURL fileURLWithPath:@"/tmp/mosaic-cpio-security" isDirectory:YES],
                          &destination, &victim);
        NSError* error = nil;
        BOOL cpioOK = [MOSAICPayload extractCPIOAtURL:cpioURL toDirectory:destination error:&error];
        BOOL cpioEscaped = [fm fileExistsAtPath:[[victim URLByAppendingPathComponent:@"owned.txt"] path]];
        Require(!cpioEscaped, @"CPIO extraction escaped through a destination symlink");
        Require(!cpioOK, @"CPIO symlink attack should fail closed");

        NSURL* malformedDestination = [NSURL fileURLWithPath:@"/tmp/mosaic-cpio-directory-payload" isDirectory:YES];
        [fm removeItemAtURL:malformedDestination error:nil];
        error = nil;
        Require(![MOSAICPayload extractCPIOAtURL:malformedDirectoryCPIO
                                      toDirectory:malformedDestination error:&error],
                @"CPIO directory entries with payload bytes must fail closed");

        PrepareEscapeTree([NSURL fileURLWithPath:@"/tmp/mosaic-xar-security" isDirectory:YES],
                          &destination, &victim);
        error = nil;
        NSArray* xarResult = [MOSAICXar extractArchiveAtURL:xarURL toDirectory:destination
                                         selectingBasenames:nil error:&error];
        BOOL xarEscaped = [fm fileExistsAtPath:[[victim URLByAppendingPathComponent:@"owned.txt"] path]];
        Require(!xarEscaped, @"XAR extraction escaped through a destination symlink");
        Require(xarResult == nil, @"XAR symlink attack should fail closed");

        NSURL* cleanCPIO = [NSURL fileURLWithPath:@"/tmp/mosaic-cpio-clean" isDirectory:YES];
        [fm removeItemAtURL:cleanCPIO error:nil];
        Require([fm createDirectoryAtURL:cleanCPIO withIntermediateDirectories:YES attributes:nil error:nil],
                @"cannot create clean CPIO destination");
        error = nil;
        Require([MOSAICPayload extractCPIOAtURL:cpioURL toDirectory:cleanCPIO error:&error],
                error.localizedDescription ?: @"clean CPIO extraction failed");
        NSData* cpioBytes = [NSData dataWithContentsOfURL:
            [cleanCPIO URLByAppendingPathComponent:@"link/owned.txt"]];
        Require([cpioBytes isEqualToData:[@"PWN!" dataUsingEncoding:NSUTF8StringEncoding]],
                @"clean CPIO payload mismatch");

        NSURL* cleanXAR = [NSURL fileURLWithPath:@"/tmp/mosaic-xar-clean" isDirectory:YES];
        [fm removeItemAtURL:cleanXAR error:nil];
        Require([fm createDirectoryAtURL:cleanXAR withIntermediateDirectories:YES attributes:nil error:nil],
                @"cannot create clean XAR destination");
        error = nil;
        NSArray* cleanXarResult = [MOSAICXar extractArchiveAtURL:xarURL toDirectory:cleanXAR
                                               selectingBasenames:nil error:&error];
        Require(cleanXarResult != nil, error.localizedDescription ?: @"clean XAR extraction failed");
        NSData* xarBytes = [NSData dataWithContentsOfURL:
            [cleanXAR URLByAppendingPathComponent:@"link/owned.txt"]];
        Require([xarBytes isEqualToData:[@"PWN!" dataUsingEncoding:NSUTF8StringEncoding]],
                @"clean XAR payload mismatch");

        fprintf(stderr, "mobile archive extraction security contracts passed\n");
        return 0;
    }
}
