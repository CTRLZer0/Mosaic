/*
 * Mosaic — Qt/Cocoa NSOpenGL ABI contract
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: exact Objective-C ABI signatures for AppKit NSOpenGL scalar APIs.
 * Changelog:
 * - 2026-08-30 — apply semantic per-context wrappers after exact ABI locking.
 * - 2026-08-29 — align pixel-format and virtual-screen selectors to GLint/u32.
 */

#include <stdint.h>

/*
 * NSOpenGLPixelFormatAttribute is uint32_t, while virtual-screen values and
 * counts are GLint. Keep these wrappers separate from the semantic model above
 * so the runtime method encodings match AppKit exactly on arm64.
 */
static void MosaicOpenGLPixelFormatGetValuesABI(id self, SEL _cmd, int32_t* values,
                                                uint32_t attribute,
                                                int32_t virtualScreen) {
    MosaicOpenGLPixelFormatGetValues(self, _cmd, (int*)values,
                                     (NSInteger)attribute,
                                     (NSInteger)virtualScreen);
}

static int32_t MosaicOpenGLPixelFormatVirtualScreensABI(id self, SEL _cmd) {
    return (int32_t)MosaicOpenGLPixelFormatVirtualScreens(self, _cmd);
}

static int32_t MosaicOpenGLContextCurrentVirtualScreenABI(id self, SEL _cmd) {
    return (int32_t)MosaicOpenGLContextCurrentVirtualScreen(self, _cmd);
}

static void MosaicOpenGLContextSetCurrentVirtualScreenABI(id self, SEL _cmd,
                                                          int32_t screen) {
    MosaicOpenGLContextSetCurrentVirtualScreen(self, _cmd, (NSInteger)screen);
}

/*
 * A subclass is intentional: Objective-C guarantees +load runs on a superclass
 * before its subclass, so the semantic installer in MosaicAppKitQtOpenGL.inc
 * finishes first and this final pass can safely lock the exact scalar ABI.
 */
@interface MOSAICQtOpenGLABIContractInstaller : MOSAICQtOpenGLCompatibilityInstaller
@end

@implementation MOSAICQtOpenGLABIContractInstaller
+ (void)load {
    Class pixelFormat = NSClassFromString(@"NSOpenGLPixelFormat");
    if (pixelFormat != Nil) {
        class_replaceMethod(pixelFormat,
            sel_registerName("getValues:forAttribute:forVirtualScreen:"),
            (IMP)MosaicOpenGLPixelFormatGetValuesABI,
            "v@:^iIi");
        class_replaceMethod(pixelFormat,
            sel_registerName("numberOfVirtualScreens"),
            (IMP)MosaicOpenGLPixelFormatVirtualScreensABI,
            "i@:");
    }

    Class context = NSClassFromString(@"NSOpenGLContext");
    if (context != Nil) {
        class_replaceMethod(context,
            sel_registerName("currentVirtualScreen"),
            (IMP)MosaicOpenGLContextCurrentVirtualScreenABI,
            "i@:");
        class_replaceMethod(context,
            sel_registerName("setCurrentVirtualScreen:"),
            (IMP)MosaicOpenGLContextSetCurrentVirtualScreenABI,
            "v@:i");
    }
}
@end

/*
 * The semantic layer is deliberately included after the ABI installer. Its
 * wrappers preserve the exact encodings above while replacing process-global
 * or fabricated behavior with per-context state and structured faults.
 */
#include "MosaicAppKitQtOpenGLSemanticPatch.inc"
