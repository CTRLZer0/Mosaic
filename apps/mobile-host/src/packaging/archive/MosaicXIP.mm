/*
 * Mosaic — XIP application importer.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: extracts the XAR Content member, decodes Apple's block-compression
 * framing and materializes the resulting CPIO without invoking xip(1), xar(1),
 * cpio(1), or another host utility.
 * Changelog:
 * - 2026-09-02 — share the block-compression/CPIO path with PKG import.
 * - 2026-09-02 — initial implementation.
 */

#import "MosaicXIP.h"

#import "MosaicPayload.h"
#import "MosaicXar.h"
#import "MosaicZip.h"

static NSString* const MOSAICXIPErrorDomain = @"dev.mosaic.archive.xip";

static NSError* MOSAICXIPError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:MOSAICXIPErrorDomain code:code
                            userInfo:@{NSLocalizedDescriptionKey : message}];
}

@implementation MOSAICXIP

+ (NSArray<NSURL*>*)extractApplicationBundlesAtURL:(NSURL*)xipURL
                                       toDirectory:(NSURL*)destinationDirectory
                                          progress:(MOSAICXIPProgressHandler)progress
                                             error:(NSError**)error {
    NSFileManager* fm = NSFileManager.defaultManager;
    NSURL* xarRoot = [NSURL fileURLWithPath:
        [NSTemporaryDirectory() stringByAppendingPathComponent:
            [@"MosaicXIPXar-" stringByAppendingString:NSUUID.UUID.UUIDString]]
        isDirectory:YES];
    NSURL* expandedRoot = [destinationDirectory URLByAppendingPathComponent:@"expanded"
                                                                isDirectory:YES];
    NSURL* cpioURL = [NSURL fileURLWithPath:
        [NSTemporaryDirectory() stringByAppendingPathComponent:
            [@"MosaicXIP-" stringByAppendingFormat:@"%@.cpio", NSUUID.UUID.UUIDString]]];
    if (progress) progress(0.02);
    @try {
        NSArray<NSString*>* contentPaths = [MOSAICXar extractArchiveAtURL:xipURL
                                                              toDirectory:xarRoot
                                                       selectingBasenames:[NSSet setWithObject:@"Content"]
                                                                    error:error];
        if (contentPaths == nil) return nil;
        if (contentPaths.count == 0) {
            if (error) *error = MOSAICXIPError(1, @"Il XIP non contiene la voce Content.");
            return nil;
        }
        if (contentPaths.count != 1) {
            if (error) *error = MOSAICXIPError(2,
                @"Il XIP contiene più voci Content e viene rifiutato come ambiguo.");
            return nil;
        }
        if (progress) progress(0.20);

        NSURL* contentURL = [xarRoot URLByAppendingPathComponent:contentPaths.firstObject];
        if (![MOSAICPayload decodePayloadAtURL:contentURL toCPIOURL:cpioURL error:error]) {
            return nil;
        }
        if (progress) progress(0.55);
        if (![fm createDirectoryAtURL:expandedRoot withIntermediateDirectories:YES
                            attributes:nil error:error]) return nil;
        if (![MOSAICPayload extractCPIOAtURL:cpioURL toDirectory:expandedRoot error:error]) {
            return nil;
        }
        if (progress) progress(0.95);

        NSArray<NSURL*>* bundles = [MosaicZip appBundlesInDirectory:expandedRoot];
        if (bundles.count == 0) {
            if (error) *error = MOSAICXIPError(3,
                @"Il XIP è stato estratto correttamente ma non contiene bundle .app macOS.");
            return nil;
        }
        if (progress) progress(1.0);
        return bundles;
    } @finally {
        [fm removeItemAtURL:cpioURL error:nil];
        [fm removeItemAtURL:xarRoot error:nil];
    }
}

@end
