/*
 * Mosaic — reusable signed Mach-O cache publication.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicSignedImageCache.h"

#import <mach-o/loader.h>
#import <mach/machine.h>

#import "MosaicMachO.h"

namespace {

NSError* CacheError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.signed-cache" code:code userInfo:@{
        NSLocalizedDescriptionKey : message ?: @"Errore cache immagine firmata."
    }];
}

}  // namespace

BOOL MOSAICSignedImageCacheIsCurrent(NSString* imagePath,
                                     NSString* versionPath,
                                     NSString* expectedVersion,
                                     NSArray<NSString*>* sourcePaths) {
    if (imagePath.length == 0 || versionPath.length == 0 || expectedVersion.length == 0) return NO;
    NSString* storedVersion = [NSString stringWithContentsOfFile:versionPath
                                                        encoding:NSUTF8StringEncoding
                                                           error:nil];
    if (![storedVersion isEqualToString:expectedVersion]) return NO;

    NSData* image = [NSData dataWithContentsOfFile:imagePath
                                           options:NSDataReadingMappedIfSafe
                                             error:nil];
    MOSAICMachOInfo* info = image != nil ? MOSAICParseMachO(image, nil) : nil;
    if (info == nil || info.cputype != CPU_TYPE_ARM64 || info.filetype != MH_DYLIB ||
        !info.hasDylibIdentifier || !info.hasCodeSignature) {
        return NO;
    }

    NSDictionary* imageAttributes =
        [NSFileManager.defaultManager attributesOfItemAtPath:imagePath error:nil];
    NSDate* imageDate = imageAttributes[NSFileModificationDate];
    if (imageDate == nil) return NO;
    for (NSString* sourcePath in sourcePaths) {
        if (sourcePath.length == 0) continue;
        NSDictionary* attributes =
            [NSFileManager.defaultManager attributesOfItemAtPath:sourcePath error:nil];
        NSDate* sourceDate = attributes[NSFileModificationDate];
        if (sourceDate == nil || [imageDate compare:sourceDate] == NSOrderedAscending) return NO;
    }
    return YES;
}

BOOL MOSAICPublishSignedImageCache(NSData* signedImage,
                                   NSString* imagePath,
                                   NSString* versionPath,
                                   NSString* expectedVersion,
                                   NSError** error) {
    if (signedImage.length == 0 || imagePath.length == 0 || versionPath.length == 0 ||
        expectedVersion.length == 0) {
        if (error != nullptr) *error = CacheError(1, @"Parametri cache firmata non validi.");
        return NO;
    }

    MOSAICMachOInfo* info = MOSAICParseMachO(signedImage, error);
    if (info == nil || info.filetype != MH_DYLIB || !info.hasDylibIdentifier ||
        !info.hasCodeSignature) {
        if (error != nullptr && *error == nil) {
            *error = CacheError(2, @"L'immagine da pubblicare non è una dylib ARM64 firmata valida.");
        }
        return NO;
    }

    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSString* directory = imagePath.stringByDeletingLastPathComponent;
    if (![fileManager createDirectoryAtPath:directory
                withIntermediateDirectories:YES attributes:nil error:error]) {
        return NO;
    }

    NSString* temporaryImage = [directory stringByAppendingPathComponent:
        [NSString stringWithFormat:@".%@.%@.tmp", imagePath.lastPathComponent,
                                   NSUUID.UUID.UUIDString]];
    NSString* temporaryVersion = [directory stringByAppendingPathComponent:
        [NSString stringWithFormat:@".%@.%@.tmp", versionPath.lastPathComponent,
                                   NSUUID.UUID.UUIDString]];
    [fileManager removeItemAtPath:temporaryImage error:nil];
    [fileManager removeItemAtPath:temporaryVersion error:nil];

    NSError* innerError = nil;
    if (![signedImage writeToFile:temporaryImage options:NSDataWritingWithoutOverwriting
                            error:&innerError] ||
        ![expectedVersion writeToFile:temporaryVersion atomically:NO
                              encoding:NSUTF8StringEncoding error:&innerError]) {
        [fileManager removeItemAtPath:temporaryImage error:nil];
        [fileManager removeItemAtPath:temporaryVersion error:nil];
        if (error != nullptr) *error = innerError ?: CacheError(3, @"Scrittura cache firmata fallita.");
        return NO;
    }

    [fileManager removeItemAtPath:imagePath error:nil];
    [fileManager removeItemAtPath:versionPath error:nil];
    if (![fileManager moveItemAtPath:temporaryImage toPath:imagePath error:&innerError]) {
        [fileManager removeItemAtPath:temporaryImage error:nil];
        [fileManager removeItemAtPath:temporaryVersion error:nil];
        if (error != nullptr) *error = innerError;
        return NO;
    }
    if (![fileManager moveItemAtPath:temporaryVersion toPath:versionPath error:&innerError]) {
        [fileManager removeItemAtPath:imagePath error:nil];
        [fileManager removeItemAtPath:temporaryVersion error:nil];
        if (error != nullptr) *error = innerError;
        return NO;
    }
    return YES;
}
