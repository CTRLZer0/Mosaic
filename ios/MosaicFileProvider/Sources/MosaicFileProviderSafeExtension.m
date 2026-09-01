/*
 * Mosaic — Files.app VFS bridge placeholder contract.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: principal File Provider subclass enforcing Apple's placeholder API contract.
 * Changelog:
 * - 2026-08-29: write placeholders at placeholderURLForURL using NSFileProviderItem metadata.
 */
#import <FileProvider/FileProvider.h>

NS_ASSUME_NONNULL_BEGIN

/// The core provider lives in MosaicFileProviderExtension.m. Keep this narrow
/// declaration local so the implementation remains private to the appex while
/// the principal subclass can correct platform-facing behavior without
/// duplicating the VFS backend.
@interface MosaicFileProviderExtension : NSFileProviderExtension
@end

@interface MosaicFileProviderSafeExtension : MosaicFileProviderExtension
@end

@implementation MosaicFileProviderSafeExtension

- (void)providePlaceholderAtURL:(NSURL*)url
              completionHandler:(void (^)(NSError* _Nullable error))completionHandler {
    NSFileProviderItemIdentifier identifier = [self persistentIdentifierForItemAtURL:url];
    if (identifier == nil) {
        completionHandler([NSError errorWithDomain:@"dev.mosaic.fileprovider"
                                              code:70
                                          userInfo:@{
            NSLocalizedDescriptionKey : @"URL placeholder fuori dallo storage provider."
        }]);
        return;
    }

    NSError* itemError = nil;
    id<NSFileProviderItem> item = [self itemForIdentifier:identifier error:&itemError];
    if (item == nil) {
        completionHandler(itemError ?: [NSError fileProviderErrorForNonExistentItemWithIdentifier:identifier]);
        return;
    }

    NSURL* placeholderURL = [NSFileProviderManager placeholderURLForURL:url];
    if (placeholderURL == nil) {
        completionHandler([NSError errorWithDomain:@"dev.mosaic.fileprovider"
                                              code:71
                                          userInfo:@{
            NSLocalizedDescriptionKey : @"Impossibile derivare l'URL placeholder File Provider."
        }]);
        return;
    }

    NSError* directoryError = nil;
    if (![NSFileManager.defaultManager createDirectoryAtURL:placeholderURL.URLByDeletingLastPathComponent
                                withIntermediateDirectories:YES
                                                 attributes:nil
                                                      error:&directoryError]) {
        completionHandler(directoryError);
        return;
    }

    NSError* placeholderError = nil;
    [NSFileProviderManager writePlaceholderAtURL:placeholderURL
                                     withMetadata:item
                                            error:&placeholderError];
    completionHandler(placeholderError);
}

@end

NS_ASSUME_NONNULL_END
