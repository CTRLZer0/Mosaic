/*
 * Mosaic — guest menu bridge host adapter.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: requests bounded NSMenu snapshots and sends selected menu actions.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#import "MosaicGuestConsoleController.h"

#import "MosaicLaunch.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMosaicLegacyRunnerGroup = @"group.dev.mosaic.shared";
static NSUInteger const kMosaicMenuMaximumSnapshotBytes = 256 * 1024;

/// The storage itself remains private to MosaicGuestConsoleController. This
/// companion implementation redeclares the existing Objective-C accessor so it
/// can reuse the controller's generation-keyed transport without KVC/runtime
/// ivar access.
@interface MosaicGuestConsoleController ()
@property(nonatomic, copy, nullable) NSString* guestInputKey;
@end

@implementation MosaicGuestConsoleController (MenuBridge)

- (NSURL*)mosaic_menuSnapshotURLForInputKey:(NSString*)inputKey {
    if (inputKey.length == 0) return nil;
    NSURL* group = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:kMosaicLegacyRunnerGroup];
    if (group == nil) return nil;
    NSURL* directory = [group URLByAppendingPathComponent:@"MosaicRunner/menu" isDirectory:YES];
    return [[directory URLByAppendingPathComponent:inputKey]
        URLByAppendingPathExtension:@"json"];
}

- (NSArray<NSDictionary*>*)mosaic_readMenuSnapshotAtURL:(NSURL*)url {
    if (url == nil) return nil;
    NSDictionary* attributes = [NSFileManager.defaultManager attributesOfItemAtPath:url.path error:nil];
    unsigned long long size = [attributes[NSFileSize] unsignedLongLongValue];
    if (size == 0 || size > kMosaicMenuMaximumSnapshotBytes) return nil;
    NSData* data = [NSData dataWithContentsOfURL:url options:NSDataReadingMappedIfSafe error:nil];
    if (data.length == 0 || data.length > kMosaicMenuMaximumSnapshotBytes) return nil;
    NSDictionary* envelope = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
    if (![envelope isKindOfClass:NSDictionary.class]) return nil;
    NSString* guestKey = [envelope[@"guestKey"] isKindOfClass:NSString.class]
        ? envelope[@"guestKey"] : @"";
    if (guestKey.length > 0 && ![guestKey isEqualToString:self.guestInputKey]) return nil;
    NSArray* items = [envelope[@"items"] isKindOfClass:NSArray.class] ? envelope[@"items"] : nil;
    return items;
}

- (void)mosaic_pollMenuSnapshotAtURL:(NSURL*)url
                             attempt:(NSUInteger)attempt
                          completion:(void (^)(NSArray<NSDictionary*>*))completion {
    NSArray<NSDictionary*>* items = [self mosaic_readMenuSnapshotAtURL:url];
    if (items != nil) {
        dispatch_async(dispatch_get_main_queue(), ^{ completion(items); });
        return;
    }
    if (attempt >= 8) {
        dispatch_async(dispatch_get_main_queue(), ^{ completion(@[]); });
        return;
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.04 * NSEC_PER_SEC)),
                   dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        [self mosaic_pollMenuSnapshotAtURL:url attempt:attempt + 1 completion:completion];
    });
}

- (void)requestGuestMenuSnapshot:(void (^)(NSArray<NSDictionary*>*))completion {
    if (completion == nil) return;
    NSString* inputKey = self.guestInputKey;
    NSURL* snapshotURL = [self mosaic_menuSnapshotURLForInputKey:inputKey];
    if (inputKey.length == 0 || snapshotURL == nil) {
        dispatch_async(dispatch_get_main_queue(), ^{ completion(@[]); });
        return;
    }
    NSDictionary* request = @{ @"kind": @"menuSnapshot" };
    if (!MOSAICSendGuestInputEvent(inputKey, request)) {
        dispatch_async(dispatch_get_main_queue(), ^{ completion(@[]); });
        return;
    }
    // A guest key is a per-launch UUID, therefore any file at this path belongs
    // to this exact session. Reusing an existing snapshot is valid while the
    // fresh request is being processed and avoids visible menu-bar flicker.
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        [self mosaic_pollMenuSnapshotAtURL:snapshotURL attempt:0 completion:completion];
    });
}

- (void)performGuestMenuCommandPath:(NSArray<NSNumber*>*)path {
    if (self.guestInputKey.length == 0 || path.count == 0 || path.count > 8) return;
    NSMutableArray<NSNumber*>* validated = [NSMutableArray arrayWithCapacity:path.count];
    for (id component in path) {
        if (![component isKindOfClass:NSNumber.class]) return;
        NSInteger index = [component integerValue];
        if (index < 0 || index > 4096) return;
        [validated addObject:@(index)];
    }
    MOSAICSendGuestInputEvent(self.guestInputKey, @{
        @"kind": @"menuAction",
        @"path": validated,
    });
}

@end

NS_ASSUME_NONNULL_END
