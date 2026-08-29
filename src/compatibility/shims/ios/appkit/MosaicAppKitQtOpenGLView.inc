/*
 * Mosaic — Qt/Cocoa OpenGL view contract
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: NSView state queried by QCocoaGLContext while attaching a drawable.
 * Changelog:
 * - 2026-08-29 — implement wantsBestResolutionOpenGLSurface for QNSView.
 */

#import <Foundation/Foundation.h>
#import <objc/runtime.h>

static char kMosaicQtBestResolutionOpenGLSurfaceKey;

@interface NSView (MosaicQtOpenGLViewContract)
@property(nonatomic, assign) BOOL wantsBestResolutionOpenGLSurface;
@end

@implementation NSView (MosaicQtOpenGLViewContract)
- (BOOL)wantsBestResolutionOpenGLSurface {
    NSNumber* value = objc_getAssociatedObject(self,
                                                &kMosaicQtBestResolutionOpenGLSurfaceKey);
    /* AppKit/Qt normally prefers the high-DPI drawable unless explicitly disabled. */
    return value != nil ? value.boolValue : YES;
}

- (void)setWantsBestResolutionOpenGLSurface:(BOOL)enabled {
    objc_setAssociatedObject(self,
                             &kMosaicQtBestResolutionOpenGLSurfaceKey,
                             @(enabled),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
@end
