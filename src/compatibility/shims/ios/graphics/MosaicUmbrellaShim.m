/*
 * Mosaic — native framework umbrella shim
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS graphics and system SDK compatibility shim.
 * Changelog:
 * - 2026-08-27 — moved from the app-extension tree into the shared compatibility layer.
 * - 2026-08-27 — add the missing Foundation NSAffineTransform identity.
 * - 2026-08-27 — expose the macOS notification sound-name constant.
 */

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

// MZ is the canonical umbrella image for native iOS frameworks that need a
// macOS-compatible identity. The packaging script creates thin re-export
// aliases (MU…NX) so each guest load command has a unique dyld path.


// Compatibility identities that are not provided as public iOS SDK surface.
// Preserve the documented Foundation NSAffineTransform value contract because
// the Swift Foundation.AffineTransform bridge stores/loads this struct.
typedef struct {
    CGFloat m11, m12, m21, m22;
    CGFloat tX, tY;
} NSAffineTransformStruct;
@interface NSAffineTransform : NSObject {
    NSAffineTransformStruct _mosaicTransformStruct;
}
+ (instancetype)transform;
@property(nonatomic) NSAffineTransformStruct transformStruct;
@end
@implementation NSAffineTransform
+ (instancetype)transform { return [[self alloc] init]; }
- (instancetype)init {
    self = [super init];
    if (self != nil) {
        _mosaicTransformStruct = (NSAffineTransformStruct){1, 0, 0, 1, 0, 0};
    }
    return self;
}
- (NSAffineTransformStruct)transformStruct { return _mosaicTransformStruct; }
- (void)setTransformStruct:(NSAffineTransformStruct)value { _mosaicTransformStruct = value; }
@end
@interface ASWebAuthenticationSessionWebBrowserSessionManager : NSObject @end
@implementation ASWebAuthenticationSessionWebBrowserSessionManager @end
@interface LAAuthenticationView : NSObject @end
@implementation LAAuthenticationView @end
@interface NSAppleEventDescriptor : NSObject @end
@implementation NSAppleEventDescriptor @end
@interface NSAppleEventManager : NSObject @end
@implementation NSAppleEventManager @end
@interface NSScriptClassDescription : NSObject @end
@implementation NSScriptClassDescription @end
@interface NSScriptCommand : NSObject @end
@implementation NSScriptCommand @end
@interface NSUniqueIDSpecifier : NSObject @end
@implementation NSUniqueIDSpecifier @end
@interface NSUserNotification : NSObject @end
@implementation NSUserNotification @end
@interface NSUserNotificationCenter : NSObject @end
@implementation NSUserNotificationCenter @end
@interface SFUniversalLink : NSObject @end
@implementation SFUniversalLink @end
/* The provider contains only ObjC class identities and native re-exports. */
NSString* const NSUserNotificationDefaultSoundName = @"NSUserNotificationDefaultSoundName";
