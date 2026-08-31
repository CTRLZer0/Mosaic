/*
 * Mosaic — native SwiftUI augmentation facade.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: stable guest framework identity that re-exports host SwiftUI,
 * activates Mosaic's existing presentation path and exposes verified lifecycle
 * boundaries without introducing a parallel transport/runtime stack.
 * Changelog:
 * - 2026-08-31: inspect App/Body through a compiler-owned generic Swift thunk.
 * - 2026-08-30: retain bridge exports under dead-strip and fail closed on scene-id exhaustion.
 * - 2026-08-30: route versioned scene create/update/close through one runner callback.
 * - 2026-08-30: make lifecycle handoff explicit: managed >0, fallback 0, reject <0.
 * - 2026-08-30: interpose SwiftUI.App.main with the exact Swift calling ABI.
 * - 2026-08-30: prepare shared Metal capture and expose bootstrap-state ABI.
 * - 2026-08-30: initial host-SwiftUI re-export anchor.
 */
#import <Foundation/Foundation.h>

#include <dlfcn.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#import "MosaicSwiftUICompat.h"

typedef void (*MosaicEnsureMetalCaptureFunction)(void);
typedef int (*MosaicRunnerSwiftUIAppMainBridgeV1)(
    const void* appMetadata,
    const void* appWitnessTable,
    const void* swiftContext);

typedef int (*MosaicRunnerSwiftUISceneBridgeV1)(
    uint32_t action,
    uint64_t instanceID,
    uint32_t kind,
    uint32_t flags,
    const char* semanticID,
    const char* title,
    double x,
    double y,
    double width,
    double height);

typedef void __attribute__((swiftcall)) MosaicSwiftUIAppMainFunction(
    const void* appMetadata,
    const void* appWitnessTable,
    void* swiftContext __attribute__((swift_context)));

/*
 * Implemented in MosaicSwiftUIAppIntrospection.swift. A generic Swift function
 * with one explicit `A.Type` parameter receives the explicit metatype followed
 * by hidden generic metadata and the `A: SwiftUI.App` witness table. Keeping the
 * call in swiftcall lets Swift itself resolve A.Body instead of Mosaic decoding
 * witness-table offsets.
 */
extern int32_t __attribute__((swiftcall)) MosaicSwiftUIInspectAppTypeV1(
    const void* explicitAppType,
    const void* appMetadata,
    const void* appWitnessTable);

enum {
    MOSAIC_SWIFTUI_SCENE_ACTION_CREATE_V1 = 1,
    MOSAIC_SWIFTUI_SCENE_ACTION_UPDATE_V1 = 2,
    MOSAIC_SWIFTUI_SCENE_ACTION_CLOSE_V1 = 3,
};

static const char* const kMosaicSwiftUIAppMainSymbol =
    "$s7SwiftUI3AppPAAE4mainyyFZ";
static const char* const kMosaicSwiftUIFrameworkPath =
    "/System/Library/Frameworks/SwiftUI.framework/SwiftUI";
static const size_t kMosaicSwiftUISemanticIDMaximumBytes = 1024;
static const size_t kMosaicSwiftUITitleMaximumBytes = 4096;
static const double kMosaicSwiftUICoordinateLimit = 10000000.0;

static MosaicSwiftUICompatStateV1 MosaicSwiftUIState = {
    MOSAIC_SWIFTUI_COMPAT_ABI_V1, 0, 0, 0
};
static BOOL MosaicSwiftUILogged = NO;
static dispatch_once_t MosaicSwiftUIOriginalMainOnce;
static MosaicSwiftUIAppMainFunction* MosaicSwiftUIOriginalMain;
static void* MosaicSwiftUIFrameworkHandle;
static _Atomic(uint64_t) MosaicSwiftUINextSceneInstanceID = 1;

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

static BOOL MosaicBoundedUTF8(const char* value, size_t maximum, BOOL allowEmpty) {
    if (value == NULL) return allowEmpty;
    const size_t length = strnlen(value, maximum + 1);
    if (length > maximum || (!allowEmpty && length == 0)) return NO;
    return [[NSString alloc] initWithBytes:value
                                    length:length
                                  encoding:NSUTF8StringEncoding] != nil;
}

static BOOL MosaicSwiftUIValidGeometry(
    double x, double y, double width, double height) {
    if (!isfinite(x) || !isfinite(y) || !isfinite(width) || !isfinite(height)) return NO;
    if (width <= 0.0 || height <= 0.0) return NO;
    return fabs(x) <= kMosaicSwiftUICoordinateLimit &&
           fabs(y) <= kMosaicSwiftUICoordinateLimit &&
           width <= kMosaicSwiftUICoordinateLimit &&
           height <= kMosaicSwiftUICoordinateLimit;
}

static BOOL MosaicSwiftUIValidSceneFlags(uint32_t flags) {
    const uint32_t supported = MOSAIC_SWIFTUI_SCENE_VISIBLE_V1 |
                               MOSAIC_SWIFTUI_SCENE_FOCUSED_V1;
    return (flags & ~supported) == 0;
}

static uint64_t MosaicSwiftUIAllocateSceneInstanceID(void) {
    uint64_t current = atomic_load_explicit(
        &MosaicSwiftUINextSceneInstanceID, memory_order_relaxed);
    while (current != 0 && current != UINT64_MAX) {
        const uint64_t next = current + 1;
        if (atomic_compare_exchange_weak_explicit(
                &MosaicSwiftUINextSceneInstanceID,
                &current,
                next,
                memory_order_relaxed,
                memory_order_relaxed)) {
            return current;
        }
    }
    // UINT64_MAX is deliberately sticky: after exhaustion the process remains
    // fail-closed instead of wrapping and aliasing a live/previous scene id.
    return 0;
}

static MosaicRunnerSwiftUISceneBridgeV1 MosaicResolveRunnerSceneBridge(void) {
    return (MosaicRunnerSwiftUISceneBridgeV1)dlsym(
        RTLD_DEFAULT, "MosaicRunnerHandleSwiftUISceneV1");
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

__attribute__((visibility("default"), used))
void MosaicSwiftUICompatAnchor(void) {
}

__attribute__((used))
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

__attribute__((used))
const MosaicSwiftUICompatStateV1* MosaicSwiftUICompatGetStateV1(void) {
    return &MosaicSwiftUIState;
}

__attribute__((used))
uint64_t MosaicSwiftUICreateSceneV1(
    MosaicSwiftUISceneKindV1 kind,
    uint32_t flags,
    const char* semanticID,
    const char* title,
    double x,
    double y,
    double width,
    double height) {
    if (kind > MOSAIC_SWIFTUI_SCENE_DOCUMENT_V1 ||
        !MosaicSwiftUIValidSceneFlags(flags) ||
        !MosaicBoundedUTF8(semanticID, kMosaicSwiftUISemanticIDMaximumBytes, NO) ||
        !MosaicBoundedUTF8(title, kMosaicSwiftUITitleMaximumBytes, YES) ||
        !MosaicSwiftUIValidGeometry(x, y, width, height) ||
        !MosaicSafeToken(getenv("MOSAIC_GUEST_FRAME_KEY"))) {
        return 0;
    }

    MosaicRunnerSwiftUISceneBridgeV1 bridge = MosaicResolveRunnerSceneBridge();
    if (bridge == NULL) return 0;

    const uint64_t instanceID = MosaicSwiftUIAllocateSceneInstanceID();
    if (instanceID == 0) return 0;

    const int result = bridge(
        MOSAIC_SWIFTUI_SCENE_ACTION_CREATE_V1,
        instanceID,
        kind,
        flags,
        semanticID,
        title != NULL ? title : "",
        x,
        y,
        width,
        height);
    return result > 0 ? instanceID : 0;
}

__attribute__((used))
int32_t MosaicSwiftUIUpdateSceneV1(
    uint64_t instanceID,
    uint32_t flags,
    double x,
    double y,
    double width,
    double height) {
    if (instanceID == 0 || !MosaicSwiftUIValidSceneFlags(flags) ||
        !MosaicSwiftUIValidGeometry(x, y, width, height)) {
        return 0;
    }
    MosaicRunnerSwiftUISceneBridgeV1 bridge = MosaicResolveRunnerSceneBridge();
    if (bridge == NULL) return 0;
    return bridge(
        MOSAIC_SWIFTUI_SCENE_ACTION_UPDATE_V1,
        instanceID,
        0,
        flags,
        "",
        "",
        x,
        y,
        width,
        height) > 0 ? 1 : 0;
}

__attribute__((used))
int32_t MosaicSwiftUICloseSceneV1(uint64_t instanceID) {
    if (instanceID == 0) return 0;
    MosaicRunnerSwiftUISceneBridgeV1 bridge = MosaicResolveRunnerSceneBridge();
    if (bridge == NULL) return 0;
    return bridge(
        MOSAIC_SWIFTUI_SCENE_ACTION_CLOSE_V1,
        instanceID,
        0,
        0,
        "",
        "",
        0.0,
        0.0,
        1.0,
        1.0) > 0 ? 1 : 0;
}

/*
 * Swift 6 emits the default protocol-extension implementation of App.main as:
 *
 *   swiftcc void(Self metadata, Self:App witness, swiftself context)
 *
 * The swift_context annotation is required: treating this as a normal C
 * function loses the swiftself register used by the MainActor entry path.
 */
__attribute__((visibility("default"), used))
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

    // Resolve the transparent fallback before touching richer generic metadata.
    // If the host implementation is unavailable, do not publish a partially
    // accepted SwiftUI bootstrap to the runner/host control plane.
    MosaicSwiftUIAppMainFunction* original = MosaicResolveHostSwiftUIAppMain();
    if (original == NULL || original == MosaicSwiftUIAppMainInterposer) {
        fprintf(stderr,
                "[MosaicSwiftUI] fatal: host SwiftUI App.main could not be resolved\n");
        fflush(stderr);
        abort();
    }

    const int32_t typeInspection = MosaicSwiftUIInspectAppTypeV1(
        appMetadata,
        appMetadata,
        appWitnessTable);
    if (typeInspection > 0) {
        MosaicSwiftUISetFlags(MOSAIC_SWIFTUI_COMPAT_APP_TYPE_INSPECTED);
    } else {
        fprintf(stderr,
                "[MosaicSwiftUI] generic App type inspection unavailable result=%d\n",
                typeInspection);
        fflush(stderr);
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
