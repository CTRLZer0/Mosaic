/*
 * Mosaic — disk-image importer.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: read-only DMG decoding/mounting boundary for application-library imports.
 * Changelog:
 * - 2026-08-27: add platform-independent extraction and progress reporting.
 */
#import "MosaicDiskImage.h"

#import <TargetConditionals.h>

#include <algorithm>
#include <filesystem>

#include <mosaic/vfs/applefs/AppleDiskUnpacker.h>

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMOSAICDiskImageErrorDomain = @"dev.mosaic.disk-image";

static NSError* MOSAICDiskImageError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:kMOSAICDiskImageErrorDomain
                               code:code
                           userInfo:@{NSLocalizedDescriptionKey : message}];
}

static BOOL MOSAICIsApplicationBundle(NSURL* url) {
    BOOL isDirectory = NO;
    if (![NSFileManager.defaultManager fileExistsAtPath:url.path isDirectory:&isDirectory] ||
        !isDirectory) {
        return NO;
    }
    NSURL* infoURL = [url URLByAppendingPathComponent:@"Contents/Info.plist"];
    NSDictionary* info = [NSDictionary dictionaryWithContentsOfURL:infoURL];
    NSString* executable = info[@"CFBundleExecutable"];
    if (![executable isKindOfClass:NSString.class] || executable.length == 0) {
        return NO;
    }
    NSURL* executableURL = [[url URLByAppendingPathComponent:@"Contents/MacOS"]
        URLByAppendingPathComponent:executable];
    BOOL executableIsDirectory = NO;
    return [NSFileManager.defaultManager fileExistsAtPath:executableURL.path
                                             isDirectory:&executableIsDirectory] &&
           !executableIsDirectory;
}

static NSArray<NSURL*>* MOSAICApplicationBundlesInDirectory(NSURL* directoryURL) {
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSDirectoryEnumerator<NSURL*>* enumerator = [fileManager
        enumeratorAtURL:directoryURL
 includingPropertiesForKeys:@[NSURLIsDirectoryKey]
                    options:NSDirectoryEnumerationSkipsHiddenFiles
               errorHandler:nil];
    NSMutableArray<NSURL*>* bundles = [NSMutableArray array];
    for (NSURL* candidate in enumerator) {
        if (![[candidate.pathExtension lowercaseString] isEqualToString:@"app"] ||
            !MOSAICIsApplicationBundle(candidate)) {
            continue;
        }
        [bundles addObject:candidate];
        [enumerator skipDescendants];
    }
    return bundles;
}

#if TARGET_OS_OSX

static NSURL* _Nullable MOSAICMountDiskImage(NSURL* imageURL, NSError** error) {
    NSPipe* output = [NSPipe pipe];
    NSTask* task = [[NSTask alloc] init];
    task.launchPath = @"/usr/bin/hdiutil";
    task.arguments = @[
        @"attach", @"-readonly", @"-nobrowse", @"-noautoopen", @"-plist", imageURL.path
    ];
    task.standardOutput = output;
    task.standardError = output;
    @try {
        [task launch];
        [task waitUntilExit];
    } @catch (NSException* exception) {
        if (error != NULL) {
            *error = MOSAICDiskImageError(1, @"Impossibile avviare il backend hdiutil.");
        }
        return nil;
    }
    NSData* data = [output.fileHandleForReading readDataToEndOfFile];
    if (task.terminationStatus != 0) {
        NSString* detail = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
        if (error != NULL) {
            *error = MOSAICDiskImageError(
                2, [NSString stringWithFormat:@"Montaggio DMG fallito: %@",
                    detail.length > 0 ? detail : @"hdiutil ha restituito un errore."]);
        }
        return nil;
    }
    NSDictionary* result = [NSPropertyListSerialization propertyListWithData:data
                                                                        options:0
                                                                         format:nil
                                                                          error:error];
    NSArray* entities = result[@"system-entities"];
    for (NSDictionary* entity in entities) {
        NSString* mountPoint = entity[@"mount-point"];
        if ([mountPoint isKindOfClass:NSString.class] && mountPoint.length > 0) {
            return [NSURL fileURLWithPath:mountPoint isDirectory:YES];
        }
    }
    if (error != NULL) {
        *error = MOSAICDiskImageError(3, @"Il DMG non contiene un volume montabile.");
    }
    return nil;
}

static void MOSAICUnmountDiskImage(NSURL* mountURL) {
    NSTask* task = [[NSTask alloc] init];
    task.launchPath = @"/usr/bin/hdiutil";
    task.arguments = @[@"detach", mountURL.path, @"-force"];
    @try {
        [task launch];
        [task waitUntilExit];
    } @catch (__unused NSException* exception) {
    }
}

#endif  // TARGET_OS_OSX

static NSError* MOSAICAppleDiskUnpackerError(
    const mosaic::vfs::applefs::Status& status) {
    NSString* message = [NSString stringWithUTF8String:status.message.c_str()];
    if (message.length == 0) {
        message = @"Il decoder Apple non ha potuto leggere il DMG.";
    }
    return MOSAICDiskImageError(6, message);
}

@implementation MOSAICDiskImage

+ (nullable NSArray<NSURL*>*)extractApplicationBundlesAtURL:(NSURL*)imageURL
                                               toDirectory:(NSURL*)destinationDirectory
                                                     error:(NSError**)error {
    return [self extractApplicationBundlesAtURL:imageURL
                                   toDirectory:destinationDirectory
                                      progress:nil
                                         error:error];
}

+ (nullable NSArray<NSURL*>*)extractApplicationBundlesAtURL:(NSURL*)imageURL
                                               toDirectory:(NSURL*)destinationDirectory
                                                  progress:(MOSAICDiskImageProgressHandler _Nullable)progress
                                                     error:(NSError**)error {
    if (![imageURL isFileURL] ||
        ![NSFileManager.defaultManager isReadableFileAtPath:imageURL.path]) {
        if (error != NULL) *error = MOSAICDiskImageError(4, @"Il file DMG non è leggibile.");
        return nil;
    }

#if TARGET_OS_OSX
    if (progress) progress(0.0);
    NSError* mountError = nil;
    NSURL* mountURL = MOSAICMountDiskImage(imageURL, &mountError);
    if (mountURL == nil) {
        if (error != NULL) *error = mountError;
        return nil;
    }
    @try {
        NSArray<NSURL*>* mountedBundles = MOSAICApplicationBundlesInDirectory(mountURL);
        if (mountedBundles.count == 0) {
            if (error != NULL) {
                *error = MOSAICDiskImageError(5, @"Il DMG non contiene un'app macOS valida.");
            }
            return nil;
        }
        NSFileManager* fileManager = NSFileManager.defaultManager;
        if (![fileManager createDirectoryAtURL:destinationDirectory
                    withIntermediateDirectories:YES attributes:nil error:error]) {
            return nil;
        }
        NSMutableArray<NSURL*>* extracted = [NSMutableArray array];
        for (NSURL* mountedBundle in mountedBundles) {
            NSString* name = mountedBundle.lastPathComponent;
            NSURL* destination = [destinationDirectory URLByAppendingPathComponent:name];
            NSUInteger suffix = 2;
            while ([fileManager fileExistsAtPath:destination.path]) {
                NSString* base = [name stringByDeletingPathExtension];
                destination = [destinationDirectory URLByAppendingPathComponent:
                    [NSString stringWithFormat:@"%@-%lu.app", base, (unsigned long)suffix++]];
            }
            if (![fileManager copyItemAtURL:mountedBundle toURL:destination error:error]) {
                return nil;
            }
            [extracted addObject:destination];
        }
        if (progress) progress(1.0);
        return extracted;
    } @finally {
        MOSAICUnmountDiskImage(mountURL);
    }
#else
    mosaic::vfs::applefs::UnpackOptions options;
    options.maxOutputBytes = 64ull * 1024ull * 1024ull * 1024ull;
    options.maxFileBytes = 16ull * 1024ull * 1024ull * 1024ull;
    double lastProgress = -1.0;
    options.progress = [progress, &lastProgress](std::uint64_t processedBytes,
                                                  std::uint64_t totalBytes) {
        if (progress == nil) return;
        const double fraction = totalBytes == 0
            ? 0.0
            : std::min(1.0, static_cast<double>(processedBytes) /
                                  static_cast<double>(totalBytes));
        if (fraction < 1.0 && lastProgress >= 0.0 && fraction - lastProgress < 0.01) {
            return;
        }
        lastProgress = fraction;
        progress(fraction);
    };
    mosaic::vfs::applefs::UnpackReport report;
    const auto status = mosaic::vfs::applefs::AppleDiskUnpacker::unpack(
        std::filesystem::path(imageURL.fileSystemRepresentation),
        std::filesystem::path(destinationDirectory.fileSystemRepresentation),
        options,
        &report);
    if (!status) {
        if (error != NULL) {
            *error = MOSAICAppleDiskUnpackerError(status);
        }
        return nil;
    }

    NSArray<NSURL*>* extracted = MOSAICApplicationBundlesInDirectory(destinationDirectory);
    if (extracted.count == 0) {
        if (error != NULL) {
            *error = MOSAICDiskImageError(5, @"Il DMG non contiene un'app macOS valida.");
        }
        return nil;
    }
    if (progress) progress(1.0);
    return extracted;
#endif
}

@end

NS_ASSUME_NONNULL_END
