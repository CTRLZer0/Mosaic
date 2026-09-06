/*
 * Mosaic — MIS desktop compatibility provider
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#import <Foundation/Foundation.h>

// IconServices.framework is private to macOS. DVTCocoaAdditionsKit only needs
// ISIcon to wrap a file URL before handing the object to NSImage. Preserve the
// typed object and its source URL; rendering remains owned by the AppKit bridge.
@interface ISIcon : NSObject
@property(nonatomic, readonly, copy) NSURL* URL;
@property(nonatomic, readonly) NSUInteger options;
- (instancetype)initWithURL:(NSURL*)URL options:(NSUInteger)options;
@end

@implementation ISIcon {
    NSURL* _URL;
    NSUInteger _options;
}
- (instancetype)initWithURL:(NSURL*)URL options:(NSUInteger)options {
    self = [super init];
    if (self != nil) {
        _URL = [URL copy];
        _options = options;
    }
    return self;
}
- (NSURL*)URL { return _URL; }
- (NSUInteger)options { return _options; }
@end
