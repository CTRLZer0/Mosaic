/*
 * Mosaic — CoreGraphics legacy compatibility
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Typed fallbacks for macOS CoreGraphics APIs absent on iOS.
 * Changelog:
 * - 2026-08-27 — replace generated zero-argument exports with ABI-typed fallbacks.
 * - 2026-08-28 — add the typed display-image rectangle fallback used by Qt Cocoa.
 */

#import <CoreGraphics/CoreGraphics.h>
#import <Metal/Metal.h>

#include <dispatch/dispatch.h>
#include <stdint.h>

typedef uint32_t CGOpenGLDisplayMask;
typedef uint32_t CGDirectDisplayID;
typedef float CGGammaValue;
typedef struct CGDisplayMode* CGDisplayModeRef;
typedef struct CGEvent* CGEventRef;
typedef uint32_t CGDisplayFadeReservationToken;
typedef float CGDisplayReservationInterval;
typedef float CGDisplayFadeInterval;
typedef float CGDisplayBlendFraction;
typedef int32_t MosaicBoolean;
typedef struct CGDisplayStream* CGDisplayStreamRef;
typedef const struct CGDisplayStreamUpdate* CGDisplayStreamUpdateRef;
typedef struct __IOSurface* IOSurfaceRef;
typedef int32_t CGDisplayStreamFrameStatus;
typedef int32_t CGDisplayStreamUpdateRectType;
typedef void (^MosaicCGDisplayStreamHandler)(CGDisplayStreamFrameStatus status,
                                             uint64_t displayTime,
                                             IOSurfaceRef frameSurface,
                                             CGDisplayStreamUpdateRef updateRef);

static const CGError kMosaicCoreGraphicsNotImplemented = kCGErrorNotImplemented;
static const CGDirectDisplayID kMosaicDisplayID = 1;

__attribute__((used, visibility("default")))
CGError CGAcquireDisplayFadeReservation(CGDisplayReservationInterval seconds,
                                         CGDisplayFadeReservationToken* token) {
    (void)seconds;
    if (token != NULL) {
        *token = 0;
    }
    return kMosaicCoreGraphicsNotImplemented;
}

__attribute__((used, visibility("default")))
CGError CGReleaseDisplayFadeReservation(CGDisplayFadeReservationToken token) {
    (void)token;
    return kMosaicCoreGraphicsNotImplemented;
}

__attribute__((used, visibility("default")))
CGError CGDisplayFade(CGDisplayFadeReservationToken token,
                      CGDisplayFadeInterval duration,
                      CGDisplayBlendFraction startBlend,
                      CGDisplayBlendFraction endBlend,
                      float redBlend, float greenBlend, float blueBlend,
                      MosaicBoolean synchronous) {
    (void)token;
    (void)duration;
    (void)startBlend;
    (void)endBlend;
    (void)redBlend;
    (void)greenBlend;
    (void)blueBlend;
    (void)synchronous;
    return kMosaicCoreGraphicsNotImplemented;
}

__attribute__((used, visibility("default")))
id<MTLDevice> CGDirectDisplayCopyCurrentMetalDevice(CGDirectDisplayID display) {
    return display == kMosaicDisplayID ? MTLCreateSystemDefaultDevice() : nil;
}

__attribute__((used, visibility("default")))
CGImageRef CGDisplayCreateImage(CGDirectDisplayID display) {
    (void)display;
    return NULL;
}

__attribute__((used, visibility("default")))
CGImageRef CGDisplayCreateImageForRect(CGDirectDisplayID display, CGRect rect) {
    (void)display;
    (void)rect;
    return NULL;
}

__attribute__((used, visibility("default")))
uint32_t CGDisplayGammaTableCapacity(CGDirectDisplayID display) {
    return display == kMosaicDisplayID ? 256 : 0;
}

__attribute__((used, visibility("default")))
CGOpenGLDisplayMask CGDisplayIDToOpenGLDisplayMask(CGDirectDisplayID display) {
    return display == kMosaicDisplayID ? 1u : 0u;
}

__attribute__((used, visibility("default")))
MosaicBoolean CGDisplayIsBuiltin(CGDirectDisplayID display) {
    return display == kMosaicDisplayID;
}

__attribute__((used, visibility("default")))
CGDirectDisplayID CGDisplayMirrorsDisplay(CGDirectDisplayID display) {
    (void)display;
    return 0;
}

__attribute__((used, visibility("default")))
uint32_t CGDisplayModeGetIOFlags(CGDisplayModeRef mode) {
    (void)mode;
    return 0;
}

__attribute__((used, visibility("default")))
uint32_t CGDisplayModelNumber(CGDirectDisplayID display) {
    return display == kMosaicDisplayID ? 1u : 0u;
}

__attribute__((used, visibility("default")))
double CGDisplayRotation(CGDirectDisplayID display) {
    (void)display;
    return 0.0;
}

__attribute__((used, visibility("default")))
CGSize CGDisplayScreenSize(CGDirectDisplayID display) {
    return display == kMosaicDisplayID ? CGSizeMake(264.0, 184.0) : CGSizeZero;
}

__attribute__((used, visibility("default")))
CGDirectDisplayID CGOpenGLDisplayMaskToDisplayID(CGOpenGLDisplayMask mask) {
    return mask == 1u ? kMosaicDisplayID : 0;
}

__attribute__((used, visibility("default")))
uint32_t CGDisplayUnitNumber(CGDirectDisplayID display) {
    return display == kMosaicDisplayID ? 1u : 0u;
}

__attribute__((used, visibility("default")))
uint32_t CGDisplayVendorNumber(CGDirectDisplayID display) {
    return display == kMosaicDisplayID ? 0x106Bu : 0u;
}

__attribute__((used, visibility("default")))
MosaicBoolean CGDisplayUsesForceToGray(CGDirectDisplayID display) {
    (void)display;
    return 0;
}

__attribute__((used, visibility("default")))
CGError CGGetDisplayTransferByTable(CGDirectDisplayID display, uint32_t capacity,
                                    CGGammaValue* redTable,
                                    CGGammaValue* greenTable,
                                    CGGammaValue* blueTable,
                                    uint32_t* sampleCount) {
    if (display != kMosaicDisplayID) {
        if (sampleCount != NULL) {
            *sampleCount = 0;
        }
        return kCGErrorIllegalArgument;
    }
    const uint32_t count = capacity > 0 ? 1u : 0u;
    if (count > 0) {
        if (redTable != NULL) *redTable = 1.0f;
        if (greenTable != NULL) *greenTable = 1.0f;
        if (blueTable != NULL) *blueTable = 1.0f;
    }
    if (sampleCount != NULL) {
        *sampleCount = count;
    }
    return kCGErrorSuccess;
}

__attribute__((used, visibility("default")))
CGError CGSetDisplayTransferByTable(CGDirectDisplayID display, uint32_t tableSize,
                                    const CGGammaValue* redTable,
                                    const CGGammaValue* greenTable,
                                    const CGGammaValue* blueTable) {
    (void)tableSize;
    (void)redTable;
    (void)greenTable;
    (void)blueTable;
    return display == kMosaicDisplayID ? kCGErrorSuccess : kCGErrorIllegalArgument;
}

__attribute__((used, visibility("default")))
CGDisplayStreamRef CGDisplayStreamCreate(CGDirectDisplayID display,
                                         size_t outputWidth,
                                         size_t outputHeight,
                                         int32_t pixelFormat,
                                         CFDictionaryRef properties,
                                         MosaicCGDisplayStreamHandler handler) {
    (void)display;
    (void)outputWidth;
    (void)outputHeight;
    (void)pixelFormat;
    (void)properties;
    (void)handler;
    return NULL;
}

__attribute__((used, visibility("default")))
CFRunLoopSourceRef CGDisplayStreamGetRunLoopSource(CGDisplayStreamRef stream) {
    (void)stream;
    return NULL;
}

__attribute__((used, visibility("default")))
CGError CGDisplayStreamStart(CGDisplayStreamRef stream) {
    return stream == NULL ? kCGErrorIllegalArgument : kMosaicCoreGraphicsNotImplemented;
}

__attribute__((used, visibility("default")))
CGError CGDisplayStreamStop(CGDisplayStreamRef stream) {
    return stream == NULL ? kCGErrorIllegalArgument : kMosaicCoreGraphicsNotImplemented;
}

__attribute__((used, visibility("default")))
const CGRect* CGDisplayStreamUpdateGetRects(CGDisplayStreamUpdateRef update,
                                            CGDisplayStreamUpdateRectType type,
                                            size_t* count) {
    (void)update;
    (void)type;
    if (count != NULL) {
        *count = 0;
    }
    return NULL;
}

__attribute__((used, visibility("default")))
CGImageRef CGWindowListCreateImage(CGRect bounds, uint32_t listOption,
                                   uint32_t windowID, uint32_t imageOption) {
    (void)bounds;
    (void)listOption;
    (void)windowID;
    (void)imageOption;
    return NULL;
}

__attribute__((used, visibility("default")))
CGImageRef CGWindowListCreateImageFromArray(CGRect bounds, CFArrayRef windowArray,
                                            uint32_t imageOption) {
    (void)bounds;
    (void)windowArray;
    (void)imageOption;
    return NULL;
}

__attribute__((used, visibility("default")))
CFArrayRef CGWindowListCopyWindowInfo(uint32_t listOption, uint32_t windowID) {
    (void)listOption;
    (void)windowID;
    return CFArrayCreate(kCFAllocatorDefault, NULL, 0, &kCFTypeArrayCallBacks);
}

__attribute__((used, visibility("default")))
CFArrayRef CGWindowListCreateDescriptionFromArray(CFArrayRef windowArray) {
    (void)windowArray;
    return CFArrayCreate(kCFAllocatorDefault, NULL, 0, &kCFTypeArrayCallBacks);
}

__attribute__((used, visibility("default")))
CFDataRef CGEventCreateData(CFAllocatorRef allocator, CGEventRef event) {
    (void)allocator;
    (void)event;
    return NULL;
}

__attribute__((used, visibility("default")))
CGEventRef CGEventCreateFromData(CFAllocatorRef allocator, CFDataRef data) {
    (void)allocator;
    (void)data;
    return NULL;
}

__attribute__((used, visibility("default")))
MosaicBoolean CGFontRenderingGetFontSmoothingDisabled(void) {
    return 0;
}

__attribute__((used, visibility("default")))
MosaicBoolean CGPreflightScreenCaptureAccess(void) {
    return 0;
}

__attribute__((used, visibility("default")))
MosaicBoolean CGRequestScreenCaptureAccess(void) {
    return 0;
}

// DVTUserInterfaceKit uses CGSFindWindowAndOwner only to refine a drag target.
// The Xcode 27 ARM64 call site establishes the eight-argument register ABI and
// treats any non-zero result as "no WindowServer match", falling back to the
// original NSWindow. iPadOS has no CGS WindowServer namespace, so preserve that
// fallback and clear every optional output rather than inventing a foreign ID.
__attribute__((used, visibility("default")))
int32_t CGSFindWindowAndOwner(uintptr_t connection, uintptr_t startWindow,
                              int32_t relation, uint32_t options,
                              const CGPoint* serverPoint, CGPoint* matchedPoint,
                              uint32_t* ownerWindow, uint32_t* matchedWindow) {
    (void)connection;
    (void)startWindow;
    (void)relation;
    (void)options;
    (void)serverPoint;
    if (matchedPoint != NULL) *matchedPoint = CGPointZero;
    if (ownerWindow != NULL) *ownerWindow = 0;
    if (matchedWindow != NULL) *matchedWindow = 0;
    return 1;
}

// These private Quartz Server symbols have no public ABI to reproduce. Keep
// their exports isolated and inert; public CoreGraphics fallbacks above use
// typed signatures and explicit return contracts.
__attribute__((used, visibility("default"))) uintptr_t CGSMainConnectionID(void) { return 0; }
__attribute__((used, visibility("default"))) uintptr_t CGSSetDenyWindowServerConnections(void) { return 0; }
__attribute__((used, visibility("default"))) uintptr_t CGSSetWindowAlpha(void) { return 0; }
__attribute__((used, visibility("default"))) uintptr_t CGSSetWindowCaptureExcludeShape(void) { return 0; }
__attribute__((used, visibility("default"))) uintptr_t CGSSetWindowTransform(void) { return 0; }
__attribute__((used, visibility("default"))) uintptr_t CGSSetWindowWarp(void) { return 0; }

__attribute__((used, visibility("default"))) CFStringRef _CGSDefaultConnection = NULL;
__attribute__((used, visibility("default"))) const CFStringRef kCGDisplayStreamColorSpace = CFSTR("kCGDisplayStreamColorSpace");
__attribute__((used, visibility("default"))) const CFStringRef kCGDisplayStreamDestinationRect = CFSTR("kCGDisplayStreamDestinationRect");
__attribute__((used, visibility("default"))) const CFStringRef kCGDisplayStreamMinimumFrameTime = CFSTR("kCGDisplayStreamMinimumFrameTime");
__attribute__((used, visibility("default"))) const CFStringRef kCGDisplayStreamPreserveAspectRatio = CFSTR("kCGDisplayStreamPreserveAspectRatio");
__attribute__((used, visibility("default"))) const CFStringRef kCGDisplayStreamShowCursor = CFSTR("kCGDisplayStreamShowCursor");
__attribute__((used, visibility("default"))) const CFStringRef kCGWindowBounds = CFSTR("kCGWindowBounds");
__attribute__((used, visibility("default"))) const CFStringRef kCGWindowIsOnscreen = CFSTR("kCGWindowIsOnscreen");
__attribute__((used, visibility("default"))) const CFStringRef kCGWindowLayer = CFSTR("kCGWindowLayer");
__attribute__((used, visibility("default"))) const CFStringRef kCGWindowName = CFSTR("kCGWindowName");
__attribute__((used, visibility("default"))) const CFStringRef kCGWindowNumber = CFSTR("kCGWindowNumber");
__attribute__((used, visibility("default"))) const CFStringRef kCGWindowOwnerName = CFSTR("kCGWindowOwnerName");
__attribute__((used, visibility("default"))) const CFStringRef kCGWindowOwnerPID = CFSTR("kCGWindowOwnerPID");
