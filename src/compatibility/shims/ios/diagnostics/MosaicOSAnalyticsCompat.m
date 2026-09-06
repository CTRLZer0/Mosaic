/*
 * Mosaic — MOA desktop compatibility provider
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#import <Foundation/Foundation.h>

// OSAnalytics.framework is private to macOS. IDEKit only imports the legacy
// crash-log transformer and its two result keys. Preserve the object ABI and
// provide a deterministic local fallback: readable reports are passed through
// as text, while invalid URLs return an NSError under the canonical error key.
__attribute__((used, visibility("default")))
NSString* const OSATransformResultError = @"xform-error";
__attribute__((used, visibility("default")))
NSString* const OSATransformResultReport = @"symbolicated_log";

@interface OSALegacyXform : NSObject
+ (NSDictionary*)transformURL:(NSURL*)url options:(NSDictionary*)options;
@end

@implementation OSALegacyXform
+ (NSDictionary*)transformURL:(NSURL*)url options:(NSDictionary*)options {
    (void)options;
    NSError* readError = nil;
    NSString* report = url != nil
        ? [NSString stringWithContentsOfURL:url encoding:NSUTF8StringEncoding error:&readError]
        : nil;
    if (report != nil) return @{ OSATransformResultReport : report };
    NSError* error = readError ?: [NSError errorWithDomain:@"dev.mosaic.OSAnalytics"
                                                      code:1
                                                  userInfo:@{NSLocalizedDescriptionKey :
                                                      @"Crash report URL is unavailable in the iOS guest."}];
    return @{ OSATransformResultError : error };
}
@end
