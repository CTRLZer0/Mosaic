/*
 * Mosaic — presentation-neutral library/import/deep-link routing.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicPresentationRoutingCoordinator.h"

#import "MosaicLibrary.h"
#import "MosaicLogManager.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicPresentationRoutingCoordinator ()
@property(nonatomic, copy) MosaicPresentationLaunchRequest launchRequest;
@property(nonatomic, copy) dispatch_block_t libraryDidChange;
@end

@implementation MosaicPresentationRoutingCoordinator
- (instancetype)initWithLaunchRequest:(MosaicPresentationLaunchRequest)launchRequest
                    libraryDidChange:(dispatch_block_t)libraryDidChange {
    self = [super init];
    if (!self) return nil;
    _launchRequest = [launchRequest copy];
    _libraryDidChange = [libraryDidChange copy];
    return self;
}
- (nullable MOSAICLibraryEntry*)entryForIdentifier:(NSString*)entryIdentifier {
    if (entryIdentifier.length == 0) return nil;
    for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
        if ([entry.entryID isEqualToString:entryIdentifier]) return entry;
    }
    return nil;
}

- (nullable MOSAICLibraryEntry*)entryForBundleIdentifier:(NSString*)bundleIdentifier {
    if (bundleIdentifier.length == 0) return nil;
    for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
        if ([entry.bundleIdentifier isEqualToString:bundleIdentifier]) return entry;
    }
    return nil;
}

- (void)publishLibraryChange {
    if (self.libraryDidChange != nil) self.libraryDidChange();
}
- (void)importExternalURLs:(NSArray<NSURL*>*)urls
                  progress:(MosaicPresentationImportProgress _Nullable)progress
                completion:(MosaicPresentationImportCompletion _Nullable)completion {
    if (urls.count == 0) {
        if (completion != nil) completion(@[], @[]);
        return;
    }
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSArray<NSError*>* errors = nil;
        NSArray<MOSAICLibraryEntry*>* imported = [MOSAICLibraryManager.sharedManager
            importBundlesAtURLs:urls errors:&errors
            progress:^(NSUInteger completed, NSUInteger total, double fraction) {
            if (progress == nil) return;
            dispatch_async(dispatch_get_main_queue(), ^{
                progress(completed, total, fraction);
            });
        }];
        dispatch_async(dispatch_get_main_queue(), ^{
            [self publishLibraryChange];
            if (completion != nil) completion(imported ?: @[], errors ?: @[]);
        });
    });
}
- (void)recordAutomationFailure:(NSString*)message bundleIdentifier:(nullable NSString*)bundleIdentifier {
    NSString* identifier = bundleIdentifier.length > 0 ? bundleIdentifier : @"Mosaic automation";
    NSString* logID = [MOSAICLogManager.sharedManager
        beginSessionForApp:identifier appVersion:nil bundleIdentifier:bundleIdentifier];
    [MOSAICLogManager.sharedManager appendLine:message toSession:logID];
    [MOSAICLogManager.sharedManager endSession:logID outcome:@"Automation Failed"];
}

- (void)launchAutomationEntry:(nullable MOSAICLibraryEntry*)entry
              bundleIdentifier:(nullable NSString*)bundleIdentifier {
    if (entry == nil) {
        [self recordAutomationFailure:[NSString stringWithFormat:
            @"[MosaicAutomation] bundle not found: %@", bundleIdentifier ?: @"(empty)"]
                        bundleIdentifier:bundleIdentifier];
        return;
    }
    [self publishLibraryChange];
    self.launchRequest(entry);
}
- (void)runAutomationForBundleIdentifier:(nullable NSString*)bundleIdentifier
                              importPath:(nullable NSString*)importPath {
    if (importPath.length == 0) {
        [self launchAutomationEntry:[self entryForBundleIdentifier:bundleIdentifier ?: @""]
                   bundleIdentifier:bundleIdentifier];
        return;
    }
    NSURL* documents = [NSFileManager.defaultManager
        URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
    NSURL* sourceURL = [importPath hasPrefix:@"/"] ? [NSURL fileURLWithPath:importPath]
        : [documents URLByAppendingPathComponent:importPath];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSArray<NSError*>* errors = nil;
        NSArray<MOSAICLibraryEntry*>* imported = [MOSAICLibraryManager.sharedManager
            importBundlesAtURLs:@[ sourceURL ] errors:&errors progress:nil];
        dispatch_async(dispatch_get_main_queue(), ^{
            [self publishLibraryChange];
            MOSAICLibraryEntry* entry = [self entryForBundleIdentifier:bundleIdentifier ?: @""];
            if (entry == nil && bundleIdentifier.length == 0) entry = imported.firstObject;
            if (entry != nil) {
                self.launchRequest(entry);
                return;
            }
            NSString* details = errors.firstObject.localizedDescription ?:
                [NSString stringWithFormat:@"import completed without a launchable bundle: %@",
                                           sourceURL.path];
            [self recordAutomationFailure:[NSString stringWithFormat:@"[MosaicAutomation] %@", details]
                          bundleIdentifier:bundleIdentifier];
        });
    });
}

- (BOOL)handleMosaicLaunchURL:(NSURL*)url {
    if (![url.scheme.lowercaseString isEqualToString:@"mosaic"] ||
        ![url.host.lowercaseString isEqualToString:@"launch"]) return NO;
    NSString* encoded = url.path.length > 1 ? [url.path substringFromIndex:1] : @"";
    NSString* entryID = [encoded stringByRemovingPercentEncoding] ?: encoded;
    MOSAICLibraryEntry* entry = [self entryForIdentifier:entryID];
    if (entry == nil) return NO;
    self.launchRequest(entry);
    return YES;
}

@end

NS_ASSUME_NONNULL_END
