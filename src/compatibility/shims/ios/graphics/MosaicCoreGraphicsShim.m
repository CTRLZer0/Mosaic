/*
 * Mosaic — CoreGraphics compatibility shim
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS graphics SDK compatibility shim.
 * Changelog:
 * - 2026-08-27 — moved from the app-extension tree into the shared compatibility layer.
 * - 2026-08-28 — return the display count for capacity-only display queries.
 * - 2026-08-28 — avoid returning non-CoreFoundation display-mode pointers.
 * - 2026-08-28 — expose the process-scoped event-tap entry point used by Qt Cocoa.
 * - 2026-08-28 — implement rectangle-based display enumeration for Qt Cocoa.
 */

#import <CoreGraphics/CoreGraphics.h>

#include <stdint.h>

// MT re-exports iOS CoreGraphics and supplies the small desktop display
// contract that iOS omits. The host rewrites guest CoreGraphics load commands
// to @rpath/MT.framework/MT.

// macOS display types omitted by the iOS SDK.
typedef uint32_t CGDirectDisplayID;
typedef uint32_t CGDisplayChangeSummaryFlags;
typedef struct CGDisplayMode* CGDisplayModeRef;
typedef void (*CGDisplayReconfigurationCallBack)(CGDirectDisplayID display,
                                                 CGDisplayChangeSummaryFlags flags,
                                                 void* userInfo);

#define MOSAIC_CG_DISPLAY_STUB(ret, name, ...) \
    __attribute__((visibility("default"))) ret name(__VA_ARGS__) { return (ret)0; }

// Chromium validates the display during static initialization. Model the
// primary iPad display instead of returning an empty display set.
typedef struct {
    size_t width;
    size_t height;
    size_t pixelWidth;
    size_t pixelHeight;
    double refreshRate;
} MosaicDisplayMode;
static MosaicDisplayMode MosaicMainMode = {1194, 834, 2388, 1668, 120.0};

__attribute__((visibility("default")))
CGDirectDisplayID CGMainDisplayID(void) { return 1; }
__attribute__((visibility("default")))
CGError CGGetActiveDisplayList(uint32_t maxDisplays, CGDirectDisplayID* displays,
                               uint32_t* displayCount) {
    if (displayCount != NULL) *displayCount = 1;
    if (maxDisplays > 0 && displays != NULL) displays[0] = 1;
    return kCGErrorSuccess;
}
__attribute__((visibility("default")))
CGError CGGetOnlineDisplayList(uint32_t maxDisplays, CGDirectDisplayID* displays,
                               uint32_t* displayCount) {
    return CGGetActiveDisplayList(maxDisplays, displays, displayCount);
}
__attribute__((visibility("default")))
CGError CGGetDisplaysWithRect(CGRect rect, uint32_t maxDisplays,
                              CGDirectDisplayID* displays,
                              uint32_t* displayCount) {
    const CGRect bounds = CGRectMake(0, 0, 1194, 834);
    const Boolean matches = CGRectEqualToRect(rect, CGRectZero) ||
                            CGRectIntersectsRect(rect, bounds);
    if (displayCount != NULL) *displayCount = matches ? 1 : 0;
    if (matches && maxDisplays > 0 && displays != NULL) displays[0] = 1;
    return kCGErrorSuccess;
}
__attribute__((visibility("default")))
CGRect CGDisplayBounds(CGDirectDisplayID display) {
    return display == 1 ? CGRectMake(0, 0, 1194, 834) : CGRectZero;
}
__attribute__((visibility("default")))
size_t CGDisplayPixelsWide(CGDirectDisplayID display) { return display == 1 ? 2388 : 0; }
__attribute__((visibility("default")))
size_t CGDisplayPixelsHigh(CGDirectDisplayID display) { return display == 1 ? 1668 : 0; }
__attribute__((visibility("default")))
size_t CGDisplayBitsPerPixel(CGDirectDisplayID display) { return display == 1 ? 32 : 0; }
__attribute__((visibility("default")))
size_t CGDisplayBitsPerSample(CGDirectDisplayID display) { return display == 1 ? 8 : 0; }
__attribute__((visibility("default")))
size_t CGDisplaySamplesPerPixel(CGDirectDisplayID display) { return display == 1 ? 4 : 0; }
__attribute__((visibility("default")))
Boolean CGDisplayIsActive(CGDirectDisplayID display) { return display == 1; }
__attribute__((visibility("default")))
Boolean CGDisplayIsMain(CGDirectDisplayID display) { return display == 1; }
__attribute__((visibility("default")))
Boolean CGDisplayIsOnline(CGDirectDisplayID display) { return display == 1; }
__attribute__((visibility("default")))
Boolean CGDisplayIsAsleep(CGDirectDisplayID display) { (void)display; return false; }
__attribute__((visibility("default")))
Boolean CGDisplayIsAlwaysInMirrorSet(CGDirectDisplayID display) { (void)display; return false; }
__attribute__((visibility("default")))
Boolean CGDisplayUsesOpenGLAcceleration(CGDirectDisplayID display) { (void)display; return true; }
// GLFW's Cocoa backend captures the display while it owns a fullscreen
// surface.  Mosaic has exactly one host-owned display and never switches an
// OS display mode, so acknowledging the request is the safe desktop-shaped
// behavior; there is no global capture state to mutate on iPadOS.
__attribute__((visibility("default")))
CGError CGDisplayCapture(CGDirectDisplayID display) {
    return display == 1 ? kCGErrorSuccess : kCGErrorIllegalArgument;
}
__attribute__((visibility("default")))
CGError CGDisplayRelease(CGDirectDisplayID display) {
    return display == 1 ? kCGErrorSuccess : kCGErrorIllegalArgument;
}
__attribute__((visibility("default")))
CFArrayRef CGDisplayCopyAllDisplayModes(CGDirectDisplayID display, CFDictionaryRef options) {
    (void)options;
    if (display != 1) return NULL;
    // CGDisplayModeRef is a CoreFoundation-managed object on macOS. A plain
    // C struct cannot be placed in a CFArray because clients may retain or
    // release each element. Return an empty owned array instead.
    return CFArrayCreate(kCFAllocatorDefault, NULL, 0, NULL);
}
__attribute__((visibility("default")))
CFArrayRef CGDisplayAvailableModes(CGDirectDisplayID display) {
    return CGDisplayCopyAllDisplayModes(display, NULL);
}
__attribute__((visibility("default")))
CGDisplayModeRef CGDisplayCopyDisplayMode(CGDirectDisplayID display) {
    (void)display;
    // Qt wraps this result in QCFType and calls CFRelease on it. Do not
    // expose MosaicMainMode as if it were a real CF object.
    return NULL;
}
__attribute__((visibility("default")))
CGDisplayModeRef CGDisplayCurrentMode(CGDirectDisplayID display) {
    return CGDisplayCopyDisplayMode(display);
}
__attribute__((visibility("default")))
CGDisplayModeRef CGDisplayBestModeForParameters(CGDirectDisplayID display,
                                                 size_t width, size_t height,
                                                 size_t bitsPerPixel, Boolean exact) {
    (void)width; (void)height; (void)bitsPerPixel; (void)exact;
    return CGDisplayCopyDisplayMode(display);
}
MOSAIC_CG_DISPLAY_STUB(CGError, CGDisplaySetDisplayMode,
                       CGDirectDisplayID, CGDisplayModeRef, CFDictionaryRef)

// Display mode accessors.
__attribute__((visibility("default")))
size_t CGDisplayModeGetWidth(CGDisplayModeRef mode) { return mode ? ((MosaicDisplayMode*)mode)->width : 0; }
__attribute__((visibility("default")))
size_t CGDisplayModeGetHeight(CGDisplayModeRef mode) { return mode ? ((MosaicDisplayMode*)mode)->height : 0; }
__attribute__((visibility("default")))
size_t CGDisplayModeGetPixelWidth(CGDisplayModeRef mode) { return mode ? ((MosaicDisplayMode*)mode)->pixelWidth : 0; }
__attribute__((visibility("default")))
size_t CGDisplayModeGetPixelHeight(CGDisplayModeRef mode) { return mode ? ((MosaicDisplayMode*)mode)->pixelHeight : 0; }
__attribute__((visibility("default")))
double CGDisplayModeGetRefreshRate(CGDisplayModeRef mode) { return mode ? ((MosaicDisplayMode*)mode)->refreshRate : 0; }
__attribute__((visibility("default")))
CFStringRef CGDisplayModeCopyPixelEncoding(CGDisplayModeRef mode) {
    return mode ? CFStringCreateWithCString(kCFAllocatorDefault, "ARGB8888", kCFStringEncodingASCII) : NULL;
}
__attribute__((visibility("default")))
CGDisplayModeRef CGDisplayModeRetain(CGDisplayModeRef mode) { return mode; }
__attribute__((visibility("default")))
void CGDisplayModeRelease(CGDisplayModeRef mode) { (void)mode; }
__attribute__((visibility("default")))
CFTypeID CGDisplayModeGetTypeID(void) {
    // The backing struct is process-owned rather than a CF object. Return a
    // stable non-zero ID so callers can distinguish it from NULL.
    return CFGetTypeID(CFSTR("MosaicDisplayMode"));
}

// Display reconfiguration callbacks are accepted as no-op registrations.
__attribute__((visibility("default")))
CGError CGDisplayRegisterReconfigurationCallback(
    CGDisplayReconfigurationCallBack callback, void* userInfo) {
    (void)callback; (void)userInfo;
    return kCGErrorSuccess;
}
__attribute__((visibility("default")))
CGError CGDisplayRemoveReconfigurationCallback(
    CGDisplayReconfigurationCallBack callback, void* userInfo) {
    (void)callback; (void)userInfo;
    return kCGErrorSuccess;
}

// Display color space and UUID.
__attribute__((visibility("default")))
CGColorSpaceRef CGDisplayCopyColorSpace(CGDirectDisplayID display) {
    return display == 1 ? CGColorSpaceCreateDeviceRGB() : NULL;
}
__attribute__((visibility("default")))
CFUUIDRef CGDisplayCreateUUIDFromDisplayID(CGDirectDisplayID display) {
    return display == 1 ? CFUUIDCreate(kCFAllocatorDefault) : NULL;
}

// macOS event types omitted by the iOS SDK.
typedef struct CGEvent* CGEventRef;
typedef struct CGEventSource* CGEventSourceRef;
typedef struct __CFMachPort* CFMachPortRef;
typedef void* CGEventTapProxy;
typedef uint32_t CGEventTapLocation;
typedef uint32_t CGEventTapPlacement;
typedef uint32_t CGEventTapOptions;
typedef uint32_t CGEventType;
typedef int64_t CGEventField;
typedef uint64_t CGEventFlags;
typedef uint32_t CGEventSourceStateID;
typedef uint32_t CGMouseButton;
typedef uint32_t CGScrollEventUnit;
typedef uint16_t CGKeyCode;
typedef unsigned long UniCharCount;
typedef uint16_t UniChar;
typedef double CFTimeInterval;
typedef void (*CGEventTapCallBack)(CGEventTapProxy proxy,
                                   CGEventType type,
                                   CGEventRef event,
                                   void* refcon);

#define MOSAIC_CG_EVENT_STUB(ret, name, ...) \
    __attribute__((visibility("default"))) ret name(__VA_ARGS__) { return (ret)0; }
#define MOSAIC_CG_EVENT_VOID_STUB(name, ...) \
    __attribute__((visibility("default"))) void name(__VA_ARGS__) { }
#define MOSAIC_CG_EVENT_NULL_STUB(ret, name, ...) \
    __attribute__((visibility("default"))) ret name(__VA_ARGS__) { return NULL; }

// Cursor and mouse association operations are not available on iOS.
MOSAIC_CG_EVENT_VOID_STUB(CGAssociateMouseAndMouseCursorPosition, Boolean)
MOSAIC_CG_EVENT_VOID_STUB(CGWarpMouseCursorPosition, CGPoint)
MOSAIC_CG_EVENT_VOID_STUB(CGDisplayMoveCursorToPoint, CGDirectDisplayID, CGPoint)
MOSAIC_CG_EVENT_VOID_STUB(CGDisplayHideCursor, CGDirectDisplayID)
MOSAIC_CG_EVENT_VOID_STUB(CGDisplayShowCursor, CGDirectDisplayID)
MOSAIC_CG_EVENT_VOID_STUB(CGSetLocalEventsSuppressionInterval, CFTimeInterval)
MOSAIC_CG_EVENT_VOID_STUB(CGGetLastMouseDelta, int32_t*, int32_t*)

// GLFW only probes the event source handle during initialization, so provide a
// stable process-owned token without exposing a fake CoreFoundation object.
__attribute__((visibility("default")))
CGEventSourceRef CGEventSourceCreate(CGEventSourceStateID stateID) {
    (void)stateID;
    static char s_event_source = 0;
    return (CGEventSourceRef)&s_event_source;
}
MOSAIC_CG_EVENT_VOID_STUB(CGEventSourceSetLocalEventsSuppressionInterval,
                          CGEventSourceRef, CFTimeInterval)
MOSAIC_CG_EVENT_STUB(CFTimeInterval, CGEventSourceSecondsSinceLastEventType,
                     CGEventSourceRef, CGEventSourceStateID, CGEventType)
MOSAIC_CG_EVENT_STUB(Boolean, CGEventSourceKeyState, CGEventSourceStateID, CGKeyCode)
MOSAIC_CG_EVENT_STUB(CGEventFlags, CGEventSourceFlagsState, CGEventSourceStateID)
MOSAIC_CG_EVENT_NULL_STUB(CGEventRef, CGEventCreate, CGEventSourceRef)
MOSAIC_CG_EVENT_NULL_STUB(CGEventRef, CGEventCreateMouseEvent,
                          CGEventSourceRef, CGEventType, CGPoint, CGMouseButton)
MOSAIC_CG_EVENT_NULL_STUB(CGEventRef, CGEventCreateScrollWheelEvent,
                          CGEventSourceRef, CGScrollEventUnit, uint32_t, int32_t, ...)
// Quartz exports CGEventCreateKeyboardEvent on macOS. Keep the historical
// Mosaic misspelling as an ABI compatibility alias for already-prepared guests,
// but expose the canonical symbol used by desktop applications.
MOSAIC_CG_EVENT_NULL_STUB(CGEventRef, CGEventCreateKeyboardEvent,
                          CGEventSourceRef, CGKeyCode, Boolean)
MOSAIC_CG_EVENT_NULL_STUB(CGEventRef, CGEventCreateKeyEvent,
                          CGEventSourceRef, CGKeyCode, Boolean)
MOSAIC_CG_EVENT_STUB(CGEventType, CGEventGetType, CGEventRef)
__attribute__((visibility("default")))
CGPoint CGEventGetLocation(CGEventRef event) {
    (void)event;
    return CGPointZero;
}
MOSAIC_CG_EVENT_VOID_STUB(CGEventSetLocation, CGEventRef, CGPoint)
MOSAIC_CG_EVENT_VOID_STUB(CGEventPost, CGEventTapLocation, CGEventRef)
MOSAIC_CG_EVENT_VOID_STUB(CGEventPostToPid, pid_t, CGEventRef)
MOSAIC_CG_EVENT_VOID_STUB(CGEventSetIntegerValueField, CGEventRef, CGEventField, int64_t)
MOSAIC_CG_EVENT_STUB(int64_t, CGEventGetIntegerValueField, CGEventRef, CGEventField)
MOSAIC_CG_EVENT_VOID_STUB(CGEventSetFlags, CGEventRef, CGEventFlags)
MOSAIC_CG_EVENT_STUB(CGEventFlags, CGEventGetFlags, CGEventRef)

// iOS omits the desktop Quartz event-copy/value APIs from its runtime export
// surface. Mosaic does not manufacture native CGEvent objects: NSEvent input is
// delivered through the AppKit compatibility layer. Match CoreGraphics' NULL
// baseline for events without a Quartz backing object, verified against macOS.
__attribute__((used, visibility("default")))
CGEventRef CGEventCreateCopy(CGEventRef event) {
    (void)event;
    return NULL;
}

__attribute__((used, visibility("default")))
double CGEventGetDoubleValueField(CGEventRef event, CGEventField field) {
    (void)event;
    (void)field;
    return 0.0;
}

__attribute__((used, visibility("default")))
void CGEventSetDoubleValueField(CGEventRef event, CGEventField field, double value) {
    (void)event;
    (void)field;
    (void)value;
}

__attribute__((used, visibility("default")))
bool CGEventSourceButtonState(CGEventSourceStateID stateID, CGMouseButton button) {
    (void)stateID;
    (void)button;
    return false;
}
MOSAIC_CG_EVENT_VOID_STUB(CGEventKeyboardSetUnicodeString,
                          CGEventRef, UniCharCount, const UniChar*)
MOSAIC_CG_EVENT_VOID_STUB(CGEventGetUnicodeString,
                          CGEventRef, UniCharCount, UniCharCount*, UniChar*)
MOSAIC_CG_EVENT_NULL_STUB(CFMachPortRef, CGEventTapCreate,
                          CGEventTapLocation, CGEventTapPlacement,
                          CGEventTapOptions, CGEventType,
                          CGEventTapCallBack, void*)
MOSAIC_CG_EVENT_NULL_STUB(CFMachPortRef, CGEventTapCreateForPid,
                          pid_t, CGEventTapPlacement, CGEventTapOptions,
                          CGEventType, CGEventTapCallBack, void*)
MOSAIC_CG_EVENT_VOID_STUB(CGEventTapEnable, CFMachPortRef, Boolean)
