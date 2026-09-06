/*
 * Mosaic — macOS framework compatibility surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS compatibility classes for optional macOS services.
 * Changelog:
 * - 2026-08-30 — forward OpenGL state/query APIs to GLES and correct scalar return ABIs.
 * - 2026-08-27 — moved from the app-extension tree into the shared compatibility layer.
 * - 2026-08-27 — implement the LaunchServices default-handler entry point.
 * - 2026-08-27 — implement the Accessibility trust query for iOS guests.
 * - 2026-08-27 — expose the Accessibility trust-prompt option key.
 * - 2026-08-28 — expose the Carbon text-input handoff used by Qt 6.
 * - 2026-08-28 — expose the typed icon lookup fallback used by Qt Cocoa.
 * - 2026-08-28 — expose the matching icon release fallback.
 * - 2026-08-28 — correct the four-argument Carbon icon lookup ABI.
 */

#import <Foundation/Foundation.h>

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

// Compatibility surface for macOS-only SDKs used by Chromium. Features that
// have an iOS equivalent are routed to native frameworks by the Mach-O patcher;
// this file only supplies optional desktop services so dyld can construct the
// image. Each stub is deliberately inert until a feature-specific bridge is
// implemented (printing, disk arbitration, global hotkeys, etc.).

// The macOS Swift AppKit overlay is not present on iOS.  MC already depends
// on MosaicAppKitCompat, so expose the one overlay entry point required by
// Swift/Flutter guests from this short install-name provider and forward it
// to the typed AppKit implementation.
extern int NSApplicationMain(int argc, const char* argv[]);
__attribute__((visibility("default")))
int MosaicSwiftNSApplicationMain(int argc, const char* argv[])
    __asm__("$s6AppKit17NSApplicationMainys5Int32VAD_SpySpys4Int8VGSgGtF");
int MosaicSwiftNSApplicationMain(int argc, const char* argv[]) {
    return NSApplicationMain(argc, argv);
}

#define MOSAIC_STUB_CLASS(name) \
    @interface name : NSObject @end \
    @implementation name @end


#define MOSAIC_STUB_FUNCTION(name) \
    __attribute__((visibility("default"))) uintptr_t name(void) { return 0; }


MOSAIC_STUB_FUNCTION(AEProcessEvent)
MOSAIC_STUB_FUNCTION(CallNextEventHandler)
MOSAIC_STUB_FUNCTION(DisableSecureEventInput)
MOSAIC_STUB_FUNCTION(EnableSecureEventInput)
MOSAIC_STUB_FUNCTION(GetApplicationEventTarget)
MOSAIC_STUB_FUNCTION(GetCurrentKeyModifiers)
MOSAIC_STUB_FUNCTION(GetEventKind)
MOSAIC_STUB_FUNCTION(GetEventParameter)
MOSAIC_STUB_FUNCTION(InstallEventHandler)
MOSAIC_STUB_FUNCTION(LMGetKbdLast)
MOSAIC_STUB_FUNCTION(LMGetKbdType)
MOSAIC_STUB_FUNCTION(ReceiveNextEvent)
MOSAIC_STUB_FUNCTION(RegisterEventHotKey)
MOSAIC_STUB_FUNCTION(ReleaseEvent)
MOSAIC_STUB_FUNCTION(RemoveEventHandler)
MOSAIC_STUB_FUNCTION(TISCopyCurrentASCIICapableKeyboardLayoutInputSource)
MOSAIC_STUB_FUNCTION(TISCopyCurrentKeyboardInputSource)
MOSAIC_STUB_FUNCTION(TISCopyCurrentKeyboardLayoutInputSource)
MOSAIC_STUB_FUNCTION(TISCopyInputMethodKeyboardLayoutOverride)
MOSAIC_STUB_FUNCTION(TISCreateASCIICapableInputSourceList)
MOSAIC_STUB_FUNCTION(TISGetInputSourceProperty)
MOSAIC_STUB_FUNCTION(TSMRemoveDocumentProperty)
MOSAIC_STUB_FUNCTION(TSMSetDocumentProperty)
MOSAIC_STUB_FUNCTION(UnregisterEventHotKey)




#define MOSAIC_STUB_CONSTANT(name) \
    __attribute__((visibility("default"))) const void* name = NULL

MOSAIC_STUB_CONSTANT(kTISPropertyInputSourceID);
MOSAIC_STUB_CONSTANT(kTISPropertyUnicodeKeyLayoutData);


// FSEvents is unavailable to an iOS-hosted macOS guest. Flutter only requires
// flush as a lifecycle synchronization point; the surrounding stream methods
// already degrade to inert MC fallbacks, so preserve the ABI and return.
__attribute__((used, visibility("default")))
void FSEventStreamFlushSync(void* stream) {
    (void)stream;
}

// ===== GENERATED-STUB-BLOCK-BEGIN =====
/* ---- funzioni stub (generate) ---- */
__attribute__((used, visibility("default"))) void* AECreateAppleEvent(void) { return 0; }
__attribute__((used, visibility("default"))) void* AECreateDesc(void) { return 0; }
__attribute__((used, visibility("default"))) void* AEDisposeDesc(void) { return 0; }
__attribute__((used, visibility("default"))) void* AEGetParamDesc(void) { return 0; }
__attribute__((used, visibility("default"))) void* AEInstallEventHandler(void) { return 0; }
__attribute__((used, visibility("default"))) void* AEPutParamDesc(void) { return 0; }
__attribute__((used, visibility("default"))) void* AERemoveEventHandler(void) { return 0; }
__attribute__((used, visibility("default"))) void* AESendMessage(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamCreate(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamGetLatestEventId(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamInvalidatete(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamRelease(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamSetDispatchQueue(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamStart(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventStreamStop(void) { return 0; }
__attribute__((used, visibility("default"))) void* FSEventsGetCurrentEventId(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSOpenFromURLSpec(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSRegisterURL(void) { return 0; }
__attribute__((used, visibility("default"))) int32_t LSSetDefaultHandlerForURLScheme(CFStringRef inURLScheme, CFStringRef inHandlerBundleID) {
    (void)inURLScheme;
    (void)inHandlerBundleID;
    return 0;
}
__attribute__((used, visibility("default"))) void* LSSharedFileListCopySnapshot(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListCreate(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListInsertItemURL(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListItemCopyProperty(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListItemCopyResolvedURL(void) { return 0; }
__attribute__((used, visibility("default"))) void* LSSharedFileListItemRemove(void) { return 0; }
__attribute__((used, visibility("default"))) void* MDItemCreate(void) { return 0; }
__attribute__((used, visibility("default"))) void* MDItemSetAttribute(void) { return 0; }
__attribute__((used, visibility("default"))) void* UCKeyTranslate(void) { return 0; }
__attribute__((used, visibility("default"))) void* sandbox_compile_string(void) { return 0; }
__attribute__((used, visibility("default"))) void* sandbox_create_params(void) { return 0; }
__attribute__((used, visibility("default"))) void* sandbox_free_params(void) { return 0; }
__attribute__((used, visibility("default"))) void* sandbox_free_profile(void) { return 0; }
__attribute__((used, visibility("default"))) void* sandbox_set_param(void) { return 0; }
/* ---- costanti stub (generate) ---- */
__attribute__((used, visibility("default"))) void* const _CSCheckFixDisable = 0;
__attribute__((used, visibility("default"))) void* const _LSSetApplicationLaunchServicesServerConnectionStatus = 0;
__attribute__((used, visibility("default"))) void* const _kLSOpenOptionBackgroundLaunchKey = 0;
__attribute__((used, visibility("default"))) void* const kLSQuarantineDataURLKey = 0;
__attribute__((used, visibility("default"))) void* const kLSQuarantineOriginURLKey = 0;
__attribute__((used, visibility("default"))) void* const kLSQuarantineTypeKey = 0;
__attribute__((used, visibility("default"))) void* const kLSQuarantineTypeOtherDownload = 0;
__attribute__((used, visibility("default"))) void* const kLSQuarantineTypeWebDownload = 0;
__attribute__((used, visibility("default"))) void* const kLSSharedFileListItemLast = 0;
__attribute__((used, visibility("default"))) void* const kLSSharedFileListLoginItemHidden = 0;
__attribute__((used, visibility("default"))) void* const kLSSharedFileListSessionLoginItems = 0;
__attribute__((used, visibility("default"))) void* const kMDItemWhereFroms = 0;
// ===== GENERATED-STUB-BLOCK-END =====