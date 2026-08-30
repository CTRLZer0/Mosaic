/*
 * Mosaic — native SwiftUI augmentation facade.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: stable guest framework identity that re-exports host SwiftUI and
 * activates Mosaic's existing cross-process presentation path.
 * Changelog:
 * - 2026-08-30: prepare shared Metal capture and expose bootstrap-state ABI.
 * - 2026-08-30: initial host-SwiftUI re-export anchor.
 */
#import <Foundation/Foundation.h>

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

#import "MosaicSwiftUICompat.h"

typedef void (*MosaicEnsureMetalCaptureFunction)(void);

static MosaicSwiftUICompatStateV1 MosaicSwiftUIState = {
    MOSAIC_SWIFTUI_COMPAT_ABI_V1, 0, 0, 0
};
static BOOL MosaicSwiftUILogged = NO;

static BOOL MosaicSafeToken(const char* value) {
    if (value == nullptr || value[0] == '\0') return NO;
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

            MosaicSwiftUIState.flags = flags;
            ++MosaicSwiftUIState.preparation_count;
            setenv("MOSAIC_SWIFTUI_COMPAT_ACTIVE", "1", 1);

            if (!MosaicSwiftUILogged) {
                MosaicSwiftUILogged = YES;
                fprintf(stderr,
                        "[MosaicSwiftUI] native facade active flags=0x%08x frame=%s metal=%s\n",
                        flags,
                        (flags & MOSAIC_SWIFTUI_COMPAT_HAS_FRAME_KEY) != 0 ? "yes" : "no",
                        (flags & MOSAIC_SWIFTUI_COMPAT_METAL_CAPTURE) != 0 ? "yes" : "no");
                fflush(stderr);
            }
            return flags;
        }
    }
}

const MosaicSwiftUICompatStateV1* MosaicSwiftUICompatGetStateV1(void) {
    return &MosaicSwiftUIState;
}

__attribute__((constructor))
static void MosaicSwiftUICompatInitialize(void) {
    (void)MosaicSwiftUIPrepareGuest();
}
