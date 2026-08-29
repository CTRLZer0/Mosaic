/*
 * Mosaic — runner compatibility resource synchronizer.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded, fail-closed replication of data-only compatibility
 * resources into every accessible runner app-group.
 * Changelog:
 * - 2026-08-30: initial Objective-C ABI catalog synchronization.
 */
#import "MosaicCompatibilityResourceSync.h"

#import "MosaicRuntimeUpdateService.h"

static NSString* const kMosaicABICatalogFileName = @"objc-abi.mosaicabi";
static NSString* const kMosaicABICatalogHeader = @"MOSAIC-OBJC-ABI\t1";
static const NSUInteger kMosaicABICatalogMaxBytes = 4 * 1024 * 1024;

static NSData* MOSAICValidatedABICatalogData(NSURL* sourceURL) {
    NSNumber* size = nil;
    if (![sourceURL getResourceValue:&size forKey:NSURLFileSizeKey error:nil] ||
        size.unsignedIntegerValue == 0 ||
        size.unsignedIntegerValue > kMosaicABICatalogMaxBytes) return nil;
    NSData* data = [NSData dataWithContentsOfURL:sourceURL
                                        options:NSDataReadingMappedIfSafe
                                          error:nil];
    if (data.length == 0 || data.length > kMosaicABICatalogMaxBytes) return nil;
    NSString* text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if (text.length == 0) return nil;
    NSRange newline = [text rangeOfCharacterFromSet:NSCharacterSet.newlineCharacterSet];
    NSString* header = newline.location == NSNotFound
        ? text
        : [text substringToIndex:newline.location];
    return [header isEqualToString:kMosaicABICatalogHeader] ? data : nil;
}

static NSArray<NSString*>* MOSAICRunnerAppGroups(void) {
    return @[
        @"group.dev.mosaic.runner.slot0",
        @"group.dev.mosaic.runner.slot1",
        @"group.dev.mosaic.runner.slot2",
        @"group.dev.mosaic.runner.slot3",
        @"group.dev.mosaic.shared",
    ];
}

void MOSAICSyncRunnerCompatibilityResources(void) {
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSURL* sourceURL = [MOSAICCompatibilityPackActivationRootURL()
        URLByAppendingPathComponent:kMosaicABICatalogFileName];
    NSData* catalog = MOSAICValidatedABICatalogData(sourceURL);

    for (NSString* appGroup in MOSAICRunnerAppGroups()) {
        @autoreleasepool {
            NSURL* groupURL = [fileManager
                containerURLForSecurityApplicationGroupIdentifier:appGroup];
            if (groupURL == nil) continue;
            NSURL* directory = [[groupURL URLByAppendingPathComponent:@"MosaicRunner"
                                                           isDirectory:YES]
                URLByAppendingPathComponent:@"compat" isDirectory:YES];
            NSURL* target = [directory URLByAppendingPathComponent:kMosaicABICatalogFileName];

            if (catalog == nil) {
                [fileManager removeItemAtURL:target error:nil];
                continue;
            }
            if (![fileManager createDirectoryAtURL:directory
                       withIntermediateDirectories:YES
                                        attributes:nil
                                             error:nil]) continue;
            NSError* writeError = nil;
            if (![catalog writeToURL:target options:NSDataWritingAtomic error:&writeError]) {
                [fileManager removeItemAtURL:target error:nil];
                NSLog(@"[MosaicCompat] unable to synchronize ABI catalog into %@: %@",
                      appGroup, writeError.localizedDescription);
            }
        }
    }
}
