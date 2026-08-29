/*
 * Mosaic — AppKit runtime surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: selector diagnostics and the shared optional-surface base class.
 * Changelog:
 * - 2026-08-29 — load Qt OpenGL drawable-view, palette and exact NSOpenGL contracts.
 * - 2026-08-29 — disable expensive Qt plugin/QPA tracing unless Mosaic diagnostics are explicitly enabled.
 * - 2026-08-29 — load the multi-window Qt lifecycle bridge.
 * - 2026-08-29 — load the Qt Cocoa modal-session bridge.
 * - 2026-08-29 — load Qt 6.8 window bootstrap extras.
 * - 2026-08-29 — load the ABI-correct Qt Cocoa window compatibility contract.
 * - 2026-08-28 — stop fabricating ABI-unsafe signatures for unknown selectors.
 * - 2026-08-28 — extract the fallback runtime from the AppKit facade.
 */

#import "MosaicAppKitCompatPrivate.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static NSUInteger MosaicAppKitTraceCount = 0;

static BOOL MosaicDiagnosticsEnabled(void) {
    const char* value = getenv("MOSAIC_DIAGNOSTICS");
    return value != NULL &&
           (strcmp(value, "1") == 0 || strcmp(value, "true") == 0 ||
            strcmp(value, "on") == 0 || strcmp(value, "yes") == 0);
}

// The runner used to force Qt's most verbose plugin and QPA categories for all
// launches. That is useful while bringing up a new application but produces a
// large amount of pipe traffic and persistent log I/O for normal sessions. This
// constructor runs after the AppKit compatibility framework is loaded and before
// the guest main entry point, so production launches become quiet without
// changing the runner's explicit MOSAIC_DIAGNOSTICS=1 troubleshooting mode.
__attribute__((constructor))
static void MosaicApplyQtDiagnosticsPolicy(void) {
    if (MosaicDiagnosticsEnabled()) return;
    setenv("QT_DEBUG_PLUGINS", "0", 1);
    setenv("QT_LOGGING_RULES", "qt.qpa.*=false", 1);
}

void MosaicTraceAppKit(const char* phase, Class objectClass, SEL selector) {
    if (MosaicAppKitTraceCount >= 256) {
        return;
    }
    MosaicAppKitTraceCount += 1;
    fprintf(stderr, "[MosaicAppKit] %s class=%s selector=%s\n",
            phase,
            objectClass != Nil ? class_getName(objectClass) : "<nil>",
            selector != NULL ? sel_getName(selector) : "<none>");
    fflush(stderr);
}

static BOOL MosaicLegacyPermissiveFallbackEnabled(void) {
    static int enabled = -1;
    if (enabled < 0) {
        const char* value = getenv("MOSAIC_APPKIT_PERMISSIVE_FALLBACK");
        enabled = value != NULL && strcmp(value, "1") == 0 ? 1 : 0;
        if (enabled) {
            fprintf(stderr,
                    "[MosaicAppKit] WARNING: permissive selector fallback is enabled; "
                    "unknown selector ABIs are not guaranteed safe\n");
            fflush(stderr);
        }
    }
    return enabled != 0;
}

// Compatibility escape hatch for diagnostics only. The old implementation
// synthesized an object-returning signature for every selector, including
// scalar and struct APIs. Keeping that behavior as the default can corrupt the
// Objective-C call ABI. Unknown selectors now fail normally unless a developer
// explicitly opts into this legacy mode while collecting traces.
static NSMethodSignature* MosaicLegacyFallbackSignature(SEL selector) {
    NSMutableString* types = [NSMutableString stringWithString:@"@@:"];
    NSString* name = NSStringFromSelector(selector);
    for (NSUInteger index = 0; index < name.length; ++index) {
        if ([name characterAtIndex:index] == ':') {
            [types appendString:@"@"];
        }
    }
    return [NSMethodSignature signatureWithObjCTypes:types.UTF8String];
}

static void MosaicReturnZero(NSInvocation* invocation) {
    const NSUInteger length = invocation.methodSignature.methodReturnLength;
    if (length == 0) {
        return;
    }
    void* zero = calloc(1, length);
    if (zero != NULL) {
        [invocation setReturnValue:zero];
        free(zero);
    }
}

@implementation MOSAICAppKitStub
- (NSMethodSignature*)methodSignatureForSelector:(SEL)selector {
    NSMethodSignature* signature = [super methodSignatureForSelector:selector];
    if (signature != nil) {
        return signature;
    }

    MosaicTraceAppKit("missing selector", object_getClass(self), selector);
    return MosaicLegacyPermissiveFallbackEnabled()
        ? MosaicLegacyFallbackSignature(selector)
        : nil;
}

- (void)forwardInvocation:(NSInvocation*)invocation {
    if (!MosaicLegacyPermissiveFallbackEnabled()) {
        [self doesNotRecognizeSelector:invocation.selector];
        return;
    }
    MosaicReturnZero(invocation);
}

+ (NSMethodSignature*)methodSignatureForSelector:(SEL)selector {
    NSMethodSignature* signature = [super methodSignatureForSelector:selector];
    if (signature != nil) {
        return signature;
    }

    MosaicTraceAppKit("missing class selector", self, selector);
    return MosaicLegacyPermissiveFallbackEnabled()
        ? MosaicLegacyFallbackSignature(selector)
        : nil;
}

+ (void)forwardInvocation:(NSInvocation*)invocation {
    if (!MosaicLegacyPermissiveFallbackEnabled()) {
        [self doesNotRecognizeSelector:invocation.selector];
        return;
    }
    MosaicReturnZero(invocation);
}
@end

// Kept as includes instead of additional Xcode sources so the compatibility
// surfaces remain part of the same runtime target in both generated and
// checked-in project configurations.
#include "MosaicAppKitQtWindow.inc"
#include "MosaicAppKitQtWindowExtras.inc"
#include "MosaicAppKitQtModal.inc"
#include "MosaicAppKitQtWindowLifecycle.inc"
#include "MosaicAppKitQtColors.inc"
#include "MosaicAppKitQtOpenGLView.inc"
#include "MosaicAppKitQtOpenGL.inc"
#include "MosaicAppKitQtOpenGLABI.inc"
