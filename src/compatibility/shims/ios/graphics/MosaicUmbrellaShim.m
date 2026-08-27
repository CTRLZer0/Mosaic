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

// Umbrella shim (MZ): reexports native frameworks + stubs macOS-only.
// Copied at build time into per-framework identities (MU Security, MV
// CoreVideo, MW Metal, MX CoreText, MY Foundation, NU AuthenticationServices,
// NV SafariServices, NW LocalAuthenticationEmbeddedUI, plus Accessibility
// group) so each macOS framework path the guest links gets a distinct dyld
// identity. Reexports make every native symbol resolvable; the stubs below
// cover the macOS-only symbols missing from iOS.


// ===== GENERATED-STUB-BLOCK-BEGIN =====
/* ---- classi ObjC stub (generate) ---- */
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
/* ---- funzioni stub (generate) ---- */
__attribute__((used, visibility("default"))) void* AuthorizationCopyRights(void) { return 0; }
__attribute__((used, visibility("default"))) void* AuthorizationCreate(void) { return 0; }
__attribute__((used, visibility("default"))) void* AuthorizationExecuteWithPrivileges(void) { return 0; }
__attribute__((used, visibility("default"))) void* AuthorizationFree(void) { return 0; }
__attribute__((used, visibility("default"))) void* AuthorizationRightGet(void) { return 0; }
__attribute__((used, visibility("default"))) void* AuthorizationRightSet(void) { return 0; }
__attribute__((used, visibility("default"))) void* CTFontCollectionCreateMatchingFontDescriptorsForFamily(void) { return 0; }
__attribute__((used, visibility("default"))) void* CVDisplayLinkCreateWithCGDisplay(void) { return 0; }
__attribute__((used, visibility("default"))) void* CVDisplayLinkGetCurrentCGDisplay(void) { return 0; }
__attribute__((used, visibility("default"))) void* CVDisplayLinkGetCurrentTime(void) { return 0; }
__attribute__((used, visibility("default"))) void* CVDisplayLinkGetNominalOutputVideoRefreshPeriod(void) { return 0; }
__attribute__((used, visibility("default"))) void* CVDisplayLinkRelease(void) { return 0; }
__attribute__((used, visibility("default"))) void* CVDisplayLinkRetain(void) { return 0; }
__attribute__((used, visibility("default"))) void* CVDisplayLinkSetOutputCallback(void) { return 0; }
__attribute__((used, visibility("default"))) void* CVDisplayLinkStart(void) { return 0; }
__attribute__((used, visibility("default"))) void* CVDisplayLinkStop(void) { return 0; }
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
/* ---- costanti stub (generate) ---- */
NSString* const NSUserNotificationDefaultSoundName = @"NSUserNotificationDefaultSoundName";
__attribute__((used, visibility("default"))) void* const MTLDeviceRemovalRequestedNotification = 0;
__attribute__((used, visibility("default"))) void* const MTLDeviceWasRemovedNotification = 0;
// ===== GENERATED-STUB-BLOCK-END =====

// macOS guests commonly enumerate devices before creating their command
// queue.  `MTLCopyAllDevices` is available on recent iOS releases, but the
// guest's rewritten Metal dependency resolves through this compatibility
// image, so provide the same contract on every supported deployment target.
// iPadOS exposes one system device; returning it here lets ANGLE/Chromium and
// other GPU clients take their native Metal path instead of treating Metal as
// unavailable.  The real API returns retained ownership, hence the explicit
// Core Foundation bridge below.
__attribute__((visibility("default")))
NSArray<id<MTLDevice>>* MTLCopyAllDevices(void) {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (device == nil) {
        return (__bridge NSArray<id<MTLDevice>>*)CFBridgingRetain(@[]);
    }
    return (__bridge NSArray<id<MTLDevice>>*)CFBridgingRetain(@[device]);
}
