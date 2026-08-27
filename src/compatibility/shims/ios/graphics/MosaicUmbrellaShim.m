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


// ===== GENERATED-STUB-BLOCK-BEGIN =====
/* Generated ABI fallbacks. Functional implementations live in category files. */
@interface NSAffineTransform : NSObject @end
@implementation NSAffineTransform @end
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
/* C entry points retained for legacy guests. Prefer typed category shims. */
__attribute__((used, visibility("default"))) void* AuthorizationCopyRights(void) { return 0; }
__attribute__((used, visibility("default"))) void* AuthorizationCreate(void) { return 0; }
__attribute__((used, visibility("default"))) void* AuthorizationExecuteWithPrivileges(void) { return 0; }
__attribute__((used, visibility("default"))) void* AuthorizationFree(void) { return 0; }
__attribute__((used, visibility("default"))) void* AuthorizationRightGet(void) { return 0; }
__attribute__((used, visibility("default"))) void* AuthorizationRightSet(void) { return 0; }
__attribute__((used, visibility("default"))) void* CTFontCollectionCreateMatchingFontDescriptorsForFamily(void) { return 0; }
__attribute__((used, visibility("default"))) void* MTLCopyAllDevicesWithObserver(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecACLCopyContents(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecACLSetContents(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecAccessCopyACLList(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecAccessCreate(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecCodeCopyGuestWithAttributes(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecIdentityCopyPreferred(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecKeychainAddCallback(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecKeychainCopyDefault(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecKeychainFindGenericPassword(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecKeychainGetStatus(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecKeychainGetUserInteractionAllowed(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecKeychainItemCopyKeychain(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecKeychainItemCreateFromContent(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecKeychainItemDelete(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecKeychainItemFreeContent(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecKeychainSetUserInteractionAllowed(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecTrustSettingsCopyCertificates(void) { return 0; }
__attribute__((used, visibility("default"))) void* SecTrustSettingsCopyTrustSettings(void) { return 0; }
/* Data symbols retained for legacy guests. */
NSString* const NSUserNotificationDefaultSoundName = @"NSUserNotificationDefaultSoundName";
__attribute__((used, visibility("default"))) void* const MTLDeviceRemovalRequestedNotification = 0;
__attribute__((used, visibility("default"))) void* const MTLDeviceWasRemovedNotification = 0;
// ===== GENERATED-STUB-BLOCK-END =====

// Return the host GPU through the macOS ownership contract.
__attribute__((visibility("default")))
NSArray<id<MTLDevice>>* MTLCopyAllDevices(void) {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (device == nil) {
        return (__bridge NSArray<id<MTLDevice>>*)CFBridgingRetain(@[]);
    }
    return (__bridge NSArray<id<MTLDevice>>*)CFBridgingRetain(@[device]);
}
