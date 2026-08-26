#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Minimal ZIP archive extractor (no external dependency beyond zlib).
///
/// Handles stored (method 0) and deflate (method 8) entries, both with and
/// without data descriptors, and protects against path traversal.
@interface MosaicZip : NSObject

/// Extracts `archiveURL` into `destinationDirectory` (created if needed).
/// Returns the list of extracted relative paths, or nil + error on failure.
+ (nullable NSArray<NSString*>*)extractArchiveAtURL:(NSURL*)archiveURL
                                       toDirectory:(NSURL*)destinationDirectory
                                             error:(NSError**)error;

/// Recursively finds .app bundles inside `directory`.
+ (NSArray<NSURL*>*)appBundlesInDirectory:(NSURL*)directory;

@end

NS_ASSUME_NONNULL_END
