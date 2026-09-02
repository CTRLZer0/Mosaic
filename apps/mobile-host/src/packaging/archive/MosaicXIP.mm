/*
 * Mosaic — XIP application importer.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: extracts the XAR Content member, prefers the public AppleArchive
 * decoder used by modern XIP files, and falls back to PBZX/gzip/raw CPIO for
 * historical archives. No command-line utility is required.
 * Changelog:
 * - 2026-09-02 — initial implementation.
 */

#import "MosaicXIP.h"

#import "MosaicPayload.h"
#import "MosaicXar.h"
#import "MosaicZip.h"

#import <AppleArchive/AppleArchive.h>

#include <fcntl.h>

static NSString* const MOSAICXIPErrorDomain = @"dev.mosaic.archive.xip";

static NSError* MOSAICXIPError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:MOSAICXIPErrorDomain code:code
                            userInfo:@{NSLocalizedDescriptionKey : message}];
}

static BOOL MOSAICExtractAppleArchive(NSURL* contentURL, NSURL* destinationURL) {
    AAByteStream input = AAFileStreamOpenWithPath(contentURL.fileSystemRepresentation, O_RDONLY, 0);
    if (input == NULL) return NO;
    AAArchiveStream decode = AADecodeArchiveInputStreamOpen(input, NULL, NULL, 0, 0);
    if (decode == NULL) {
        AAByteStreamClose(input);
        return NO;
    }
    AAArchiveStream extract = AAExtractArchiveOutputStreamOpen(
        destinationURL.fileSystemRepresentation, NULL, NULL, 1, 0);
    if (extract == NULL) {
        AAArchiveStreamClose(decode);
        AAByteStreamClose(input);
        return NO;
    }
    ssize_t entries = AAArchiveStreamProcess(decode, extract, NULL, NULL, 0, 0);
    int extractClose = AAArchiveStreamClose(extract);
    AAArchiveStreamClose(decode);
    AAByteStreamClose(input);
    return entries >= 0 && extractClose >= 0;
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
        if (progress) progress(0.18);
        NSURL* contentURL = [xarRoot URLByAppendingPathComponent:contentPaths.firstObject];
        if (![fm createDirectoryAtURL:expandedRoot withIntermediateDirectories:YES
                            attributes:nil error:error]) return nil;

        BOOL extracted = MOSAICExtractAppleArchive(contentURL, expandedRoot);
        if (!extracted) {
            // Older XIPs carry a PBZX-wrapped CPIO stream rather than an Apple
            // Archive. Reset the destination before trying the legacy path so
            // a failed decoder can never leave a mixed tree behind.
            [fm removeItemAtURL:expandedRoot error:nil];
            if (![fm createDirectoryAtURL:expandedRoot withIntermediateDirectories:YES
                                attributes:nil error:error]) return nil;
            NSURL* cpioURL = [NSURL fileURLWithPath:
                [NSTemporaryDirectory() stringByAppendingPathComponent:
                    [@"MosaicXIP-" stringByAppendingFormat:@"%@.cpio", NSUUID.UUID.UUIDString]]];
            BOOL decoded = [MOSAICPayload decodePayloadAtURL:contentURL toCPIOURL:cpioURL error:error];
            if (decoded) {
                extracted = [MOSAICPayload extractCPIOAtURL:cpioURL
                                                toDirectory:expandedRoot
                                                      error:error];
            }
            [fm removeItemAtURL:cpioURL error:nil];
        }
        if (!extracted) {
            if (error != nullptr && *error == nil) {
                *error = MOSAICXIPError(2, @"Il contenuto XIP non usa un formato supportato.");
            }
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
        [fm removeItemAtURL:xarRoot error:nil];
    }
}

@end
