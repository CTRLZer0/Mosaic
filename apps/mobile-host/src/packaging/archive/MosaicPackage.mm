/*
 * Mosaic — macOS flat package importer.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: extracts only Payload records from flat XAR packages, decodes their
 * CPIO streams and finds .app bundles. Installer scripts are never run.
 * Changelog:
 * - 2026-09-02 — initial implementation.
 */

#import "MosaicPackage.h"

#import "MosaicPayload.h"
#import "MosaicXar.h"
#import "MosaicZip.h"

static NSString* const MOSAICPackageErrorDomain = @"dev.mosaic.archive.pkg";

static NSError* MOSAICPackageError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:MOSAICPackageErrorDomain code:code
                            userInfo:@{NSLocalizedDescriptionKey : message}];
}

@implementation MOSAICPackage

+ (NSArray<NSURL*>*)extractApplicationBundlesAtURL:(NSURL*)packageURL
                                       toDirectory:(NSURL*)destinationDirectory
                                          progress:(MOSAICPackageProgressHandler)progress
                                             error:(NSError**)error {
    NSFileManager* fm = NSFileManager.defaultManager;
    NSURL* payloadRoot = [NSURL fileURLWithPath:
        [NSTemporaryDirectory() stringByAppendingPathComponent:
            [@"MosaicPKGXar-" stringByAppendingString:NSUUID.UUID.UUIDString]]
        isDirectory:YES];
    if (progress) progress(0.02);
    @try {
        NSArray<NSString*>* payloadPaths = [MOSAICXar extractArchiveAtURL:packageURL
                                                              toDirectory:payloadRoot
                                                       selectingBasenames:[NSSet setWithObject:@"Payload"]
                                                                    error:error];
        if (payloadPaths == nil) return nil;
        if (payloadPaths.count == 0) {
            if (error) *error = MOSAICPackageError(1,
                @"Il PKG non contiene alcun Payload installabile.");
            return nil;
        }
        if (![fm createDirectoryAtURL:destinationDirectory
           withIntermediateDirectories:YES attributes:nil error:error]) return nil;

        NSUInteger index = 0;
        for (NSString* relativePayloadPath in payloadPaths) {
            NSURL* payloadURL = [payloadRoot URLByAppendingPathComponent:relativePayloadPath];
            NSURL* cpioURL = [NSURL fileURLWithPath:
                [NSTemporaryDirectory() stringByAppendingPathComponent:
                    [NSString stringWithFormat:@"MosaicPKG-%@-%lu.cpio",
                        NSUUID.UUID.UUIDString, (unsigned long)index]]];
            NSURL* componentRoot = [destinationDirectory URLByAppendingPathComponent:
                [NSString stringWithFormat:@"component-%04lu", (unsigned long)index]
                                                               isDirectory:YES];
            if (![MOSAICPayload decodePayloadAtURL:payloadURL toCPIOURL:cpioURL error:error]) {
                [fm removeItemAtURL:cpioURL error:nil];
                return nil;
            }
            BOOL extracted = [MOSAICPayload extractCPIOAtURL:cpioURL
                                                 toDirectory:componentRoot
                                                       error:error];
            [fm removeItemAtURL:cpioURL error:nil];
            if (!extracted) return nil;
            index += 1;
            if (progress) {
                double fraction = 0.10 + 0.85 * ((double)index / (double)payloadPaths.count);
                progress(MIN(0.95, fraction));
            }
        }
        NSArray<NSURL*>* bundles = [MosaicZip appBundlesInDirectory:destinationDirectory];
        if (bundles.count == 0) {
            if (error) *error = MOSAICPackageError(2,
                @"Il PKG è stato estratto correttamente ma non contiene bundle .app macOS.");
            return nil;
        }
        if (progress) progress(1.0);
        return bundles;
    } @finally {
        [fm removeItemAtURL:payloadRoot error:nil];
    }
}

@end
