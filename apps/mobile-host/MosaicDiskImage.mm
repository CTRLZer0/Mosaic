/*
 * Mosaic — disk-image importer.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: read-only DMG extraction boundary for application-library imports.
 * Changelog:
 * - 2026-08-27: add safe application extraction from mounted disk images.
 */
#import "MosaicDiskImage.h"

#import <TargetConditionals.h>

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMOSAICDiskImageErrorDomain = @"dev.mosaic.disk-image";

static NSError* MOSAICDiskImageError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:kMOSAICDiskImageErrorDomain
                               code:code
                           userInfo:@{NSLocalizedDescriptionKey : message}];
}

#if TARGET_OS_OSX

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
    return [NSFileManager.defaultManager isExecutableFileAtPath:executableURL.path];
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

@implementation MOSAICDiskImage

+ (nullable NSArray<NSURL*>*)extractApplicationBundlesAtURL:(NSURL*)imageURL
                                               toDirectory:(NSURL*)destinationDirectory
                                                     error:(NSError**)error {
    if (![imageURL isFileURL] ||
        ![NSFileManager.defaultManager isReadableFileAtPath:imageURL.path]) {
        if (error != NULL) *error = MOSAICDiskImageError(4, @"Il file DMG non è leggibile.");
        return nil;
    }

#if TARGET_OS_OSX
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
        return extracted;
    } @finally {
        MOSAICUnmountDiskImage(mountURL);
    }
#else
    if (error != NULL) {
        *error = MOSAICDiskImageError(
            6,
            @"iOS non espone un'API pubblica per montare DMG. Serve un backend UDIF/HFS+ o APFS integrato; il file non è stato copiato né eseguito.");
    }
    return nil;
#endif
}

@end

NS_ASSUME_NONNULL_END
