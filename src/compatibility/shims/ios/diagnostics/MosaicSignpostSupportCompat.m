/*
 * Mosaic — MSP desktop compatibility provider
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#import <Foundation/Foundation.h>

// SignpostSupport is a macOS diagnostics helper. Xcode links its extractor and
// subsystem/category allowlist during launch-metric setup, but diagnostics must
// never become a launch dependency on iPad. Preserve typed, stateful objects and
// make filtering permissive; extraction of unavailable macOS log archives
// returns an empty collection instead of failing application bootstrap.
@interface SignpostSupportSubsystemCategoryAllowlist : NSObject
- (void)addSubsystem:(NSString*)subsystem category:(NSString*)category;
- (void)setSubsystemCategoryFilter:(id)filter;
- (BOOL)containsSubsystem:(NSString*)subsystem category:(NSString*)category;
@end
@implementation SignpostSupportSubsystemCategoryAllowlist
- (void)addSubsystem:(NSString*)subsystem category:(NSString*)category { (void)subsystem; (void)category; }
- (void)setSubsystemCategoryFilter:(id)filter { (void)filter; }
- (BOOL)containsSubsystem:(NSString*)subsystem category:(NSString*)category {
    (void)subsystem; (void)category; return YES;
}
@end

@interface SignpostSupportObjectExtractor : NSObject {
    id _subsystemCategoryFilter;
}
@property(nonatomic, strong) id subsystemCategoryFilter;
- (NSArray*)extractObjectsFromURL:(NSURL*)URL error:(NSError**)error;
@end
@implementation SignpostSupportObjectExtractor
@synthesize subsystemCategoryFilter = _subsystemCategoryFilter;
- (NSArray*)extractObjectsFromURL:(NSURL*)URL error:(NSError**)error {
    (void)URL; if (error != NULL) *error = nil; return @[];
}
@end
