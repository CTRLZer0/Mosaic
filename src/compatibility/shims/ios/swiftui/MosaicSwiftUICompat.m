/*
 * Mosaic — native SwiftUI augmentation facade.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: stable guest framework identity that re-exports host SwiftUI,
 * activates Mosaic's existing presentation path and intercepts SwiftUI.App
 * bootstrap without changing behavior until a verified Mosaic lifecycle bridge
 * takes ownership.
 * Changelog:
 * - 2026-08-30: make lifecycle handoff explicit: managed >0, fallback 0, reject <0.
 * - 2026-08-30: interpose SwiftUI.App.main with the exact Swift calling ABI.
 * - 2026-08-30: prepare shared Metal capture and expose bootstrap-state ABI.
 * - 2026-08-30: initial host-SwiftUI re-export anchor.
 */
#import <Foundation/Foundation.h>

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

#import "MosaicSwiftUICompat.h"

typedef void (*MosaicEnsureMetalCaptureFunction)(void);
typedef int (*MosaicRunnerSwiftUIAppMainBridgeV1)(
    const void* appMetadata,
    const void* appWitnessTable,
    const void* swiftContext);

typedef void __attribute__((swiftcall)) MosaicSwiftUIAppMainFunction(
    const void* appMetadata,
    const void* appWitnessTable,
    void* swiftContext __attribute__((swift_context)));

static const char* const kMosaicSwiftUIAppMainSymbol =
    "$s7SwiftUI3AppPAAE4mainyyFZ";
static const char* const kMosaicSwiftUIFrameworkPath =
    "/System/Library/Frameworks/SwiftUI.framework/SwiftUI";

static MosaicSwiftUICompatStateV1 MosaicSwiftUIState = {
    MOSAIC_SWIFTUI_COMPAT_ABI_V1, 0, 0, 0
};
static BOOL MosaicSwiftUILogged = NO;
static dispatch_once_t MosaicSwiftUIOriginalMainOnce;
static MosaicSwiftUIAppMainFunction* MosaicSwiftUIOriginalMain;
static void* MosaicSwiftUIFrameworkHandle;

static BOOL MosaicSafeToken(const char* value) {
    if (value == NULL || value[0] == '\0') return NO;
    NSString* token = [NSString stringWithUTF8String:value];
    if (token.length == 0 || token.length > 512) return NO;
    static NSCharacterSet* allowed;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        allowed = [NSCharacterSet characterSetWithCharactersInString:
            @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    });
    return [token rangeOfCharacterFromSet:allowed.invertedSet].location == NSNotFound;
}

static void MosaicSwiftUISetFlags(uint32_t flags) {
    @synchronized (NSProcessInfo.processInfo) {
        MosaicSwiftUIState.flags |= flags;
    }
}

static MosaicSwiftUIAppMainFunction* MosaicResolveHostSwiftUIAppMain(void) {
    dispatch_once(&MosaicSwiftUIOriginalMainOnce, ^{
        int flags = RTLD_LAZY | RTLD_LOCAL;
#ifdef RTLD_FIRST
        flags |= RTLD_FIRST;
#endif
        MosaicSwiftUIFrameworkHandle = dlopen(kMosaicSwiftUIFrameworkPath, flags);
        if (MosaicSwiftUIFrameworkHandle == NULL) return;

        void* symbol = dlsym(MosaicSwiftUIFrameworkHandle, kMosaicSwiftUIAppMainSymbol);
        if (symbol == NULL) return;
        MosaicSwiftUIOriginalMain = (MosaicSwiftUIAppMainFunction*)symbol;
    });
    return MosaicSwiftUIOriginalMain;
}

__attribute__((visibility("default")))
void MosaicSwiftUICompatAnchor(void) {
}

uint32_t MosaicSwiftUIPrepareGuest(void) {
    @autoreleasepool {
        @synchronized (NSProcessInfo.processInfo) {
            uint32_t flags = 0;
            if (MosaicSafeToken(getenv("MOSAIC_GUEST_FRAME_KEY"))) {
                flags |= MOSAIC_SWIFTUI_COMPAT_HAS_FRAME_KEY;
            }
            if (MosaicSafeToken(getenv("MOSAIC_RUNNER_APP_GROUP"))) {
                flags |= MOSAIC_SWIFTUI_COMPAT_HAS_RUNNER_GROUP;
            }
            if ([NSBundle.mainBundle.bundlePath.pathExtension.lowercaseString
                    isEqualToString:@"appex"]) {
                flags |= MOSAIC_SWIFTUI_COMPAT_EXTENSION_PROCESS;
            }

            MosaicEnsureMetalCaptureFunction ensureMetalCapture =
                (MosaicEnsureMetalCaptureFunction)dlsym(
                    RTLD_DEFAULT, "MosaicEnsureMetalCapture");
            if (ensureMetalCapture != NULL) {
                ensureMetalCapture();
                flags |= MOSAIC_SWIFTUI_COMPAT_METAL_CAPTURE;
            }

            MosaicSwiftUIState.flags |= flags;
            ++MosaicSwiftUIState.preparation_count;
            setenv("MOSAIC_SWIFTUI_COMPAT_ACTIVE", "1", 1);

            if (!MosaicSwiftUILogged) {
                MosaicSwiftUILogged = YES;
                fprintf(stderr,
                        "[MosaicSwiftUI] native facade active flags=0x%08x frame=%s metal=%s\n",
                        MosaicSwiftUIState.flags,
                        (MosaicSwiftUIState.flags & MOSAIC_SWIFTUI_COMPAT_HAS_FRAME_KEY) != 0
                            ? "yes" : "no",
                        (MosaicSwiftUIState.flags & MOSAIC_SWIFTUI_COMPAT_METAL_CAPTURE) != 0
                            ? "yes" : "no");
                fflush(stderr);
            }
            return MosaicSwiftUIState.flags;
        }
    }
}

const MosaicSwiftUICompatStateV1* MosaicSwiftUICompatGetStateV1(void) {
    return &MosaicSwiftUIState;
}

/*
 * Swift 6 emits the default protocol-extension implementation of App.main as:
 *
 *   swiftcc void(Self metadata, Self:App witness, swiftself context)
 *
 * The swift_context annotation is required: treating this as a normal C
 * function loses the swiftself register used by the MainActor entry path.
 */
__attribute__((visibility("default")))
void __attribute__((swiftcall)) MosaicSwiftUIAppMainInterposer(
    const void* appMetadata,
    const void* appWitnessTable,
    void* swiftContext __attribute__((swift_context)))
    __asm__("$s7SwiftUI3AppPAAE4mainyyFZ");

void __attribute__((swiftcall)) MosaicSwiftUIAppMainInterposer(
    const void* appMetadata,
    const void* appWitnessTable,
    void* swiftContext __attribute__((swift_context))) {
    MosaicSwiftUISetFlags(MOSAIC_SWIFTUI_COMPAT_APP_MAIN_INTERPOSED);
    setenv("MOSAIC_SWIFTUI_APP_MAIN_INTERCEPTED", "1", 1);

    // Resolve the transparent fallback before transferring lifecycle state to
    // the runner. If the host implementation is unavailable, do not let the
    // host believe a fallback session has become runnable.
    MosaicSwiftUIAppMainFunction* original = MosaicResolveHostSwiftUIAppMain();
    if (original == NULL || original == MosaicSwiftUIAppMainInterposer) {
        fprintf(stderr,
                "[MosaicSwiftUI] fatal: host SwiftUI App.main could not be resolved\n");
        fflush(stderr);
        abort();
    }

    MosaicRunnerSwiftUIAppMainBridgeV1 bridge =
        (MosaicRunnerSwiftUIAppMainBridgeV1)dlsym(
            RTLD_DEFAULT, "MosaicRunnerHandleSwiftUIAppMainV1");
    if (bridge != NULL) {
        MosaicSwiftUISetFlags(MOSAIC_SWIFTUI_COMPAT_APP_MAIN_BRIDGE_READY);
        const int bridgeResult = bridge(appMetadata, appWitnessTable, swiftContext);
        if (bridgeResult > 0) {
            return;
        }
        if (bridgeResult < 0) {
            fprintf(stderr,
                    "[MosaicSwiftUI] lifecycle bridge rejected App.main; using host fallback\n");
            fflush(stderr);
        }
    }

    MosaicSwiftUISetFlags(MOSAIC_SWIFTUI_COMPAT_APP_MAIN_HOST_FALLBACK);
    fprintf(stderr,
            "[MosaicSwiftUI] App.main intercepted; lifecycle bridge=%s, fallback=host SwiftUI\n",
            bridge != NULL ? "available" : "absent");
    fflush(stderr);
    original(appMetadata, appWitnessTable, swiftContext);
}

__attribute__((constructor))
static void MosaicSwiftUICompatInitialize(void) {
    (void)MosaicSwiftUIPrepareGuest();
}
