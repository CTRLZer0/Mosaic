#import <CoreGraphics/CoreGraphics.h>

#include <stdint.h>

//
// Shim CoreGraphics per iOS: il framework CoreGraphics di iOS esiste ed è
// nativo, ma manca dell'intera famiglia display di macOS (CGDisplay*,
// CGWindow*, CGEvent*). Chromium/Brave le linkano forte contro
// CoreGraphics e falliscono con "Symbol not found: _CGDisplayRegister-
// ReconfigurationCallback". Non potendo modificare il vero CoreGraphics,
// questo shim ha un'identità dyld DISTINTA (@rpath/MT.framework/MT) e
// RI-ESPORTA il CoreGraphics reale (-reexport_framework): tutti gli altri
// simboli CG restano identici (pattern umbrella, come MS/CoreFoundation),
// e qui si aggiungono le poche API desktop mancanti.
//
// L'host riscrive il load command CoreGraphics dei guest su
// @rpath/MT.framework/MT.
//

// Tipi display (CoreGraphics/… macOS)
typedef uint32_t CGDirectDisplayID;
typedef uint32_t CGDisplayChangeSummaryFlags;
typedef struct CGDisplayMode* CGDisplayModeRef;
typedef void (*CGDisplayReconfigurationCallBack)(CGDirectDisplayID display,
                                                 CGDisplayChangeSummaryFlags flags,
                                                 void* userInfo);

#define MOSAIC_CG_DISPLAY_STUB(ret, name, ...) \
    __attribute__((visibility("default"))) ret name(__VA_ARGS__) { return (ret)0; }

// Elenco display (macOS-only)
MOSAIC_CG_DISPLAY_STUB(CGDirectDisplayID, CGMainDisplayID)
MOSAIC_CG_DISPLAY_STUB(CGError, CGGetActiveDisplayList,
                       uint32_t, CGDirectDisplayID*, uint32_t*)
MOSAIC_CG_DISPLAY_STUB(CGError, CGGetOnlineDisplayList,
                       uint32_t, CGDirectDisplayID*, uint32_t*)
__attribute__((visibility("default")))
CGRect CGDisplayBounds(CGDirectDisplayID display) {
    (void)display;
    return CGRectZero;
}
MOSAIC_CG_DISPLAY_STUB(size_t, CGDisplayPixelsWide, CGDirectDisplayID)
MOSAIC_CG_DISPLAY_STUB(size_t, CGDisplayPixelsHigh, CGDirectDisplayID)
MOSAIC_CG_DISPLAY_STUB(size_t, CGDisplayBitsPerPixel, CGDirectDisplayID)
MOSAIC_CG_DISPLAY_STUB(size_t, CGDisplayBitsPerSample, CGDirectDisplayID)
MOSAIC_CG_DISPLAY_STUB(size_t, CGDisplaySamplesPerPixel, CGDirectDisplayID)
MOSAIC_CG_DISPLAY_STUB(Boolean, CGDisplayIsActive, CGDirectDisplayID)
MOSAIC_CG_DISPLAY_STUB(Boolean, CGDisplayIsMain, CGDirectDisplayID)
MOSAIC_CG_DISPLAY_STUB(Boolean, CGDisplayIsOnline, CGDirectDisplayID)
MOSAIC_CG_DISPLAY_STUB(Boolean, CGDisplayIsAsleep, CGDirectDisplayID)
MOSAIC_CG_DISPLAY_STUB(Boolean, CGDisplayIsAlwaysInMirrorSet, CGDirectDisplayID)
MOSAIC_CG_DISPLAY_STUB(Boolean, CGDisplayUsesOpenGLAcceleration, CGDirectDisplayID)
MOSAIC_CG_DISPLAY_STUB(CFArrayRef, CGDisplayCopyAllDisplayModes,
                       CGDirectDisplayID, CFDictionaryRef)
MOSAIC_CG_DISPLAY_STUB(CFArrayRef, CGDisplayAvailableModes, CGDirectDisplayID)
MOSAIC_CG_DISPLAY_STUB(CGDisplayModeRef, CGDisplayCopyDisplayMode, CGDirectDisplayID)
MOSAIC_CG_DISPLAY_STUB(CGDisplayModeRef, CGDisplayCurrentMode, CGDirectDisplayID)
MOSAIC_CG_DISPLAY_STUB(CGDisplayModeRef, CGDisplayBestModeForParameters,
                       CGDirectDisplayID, size_t, size_t, size_t, Boolean)
MOSAIC_CG_DISPLAY_STUB(CGError, CGDisplaySetDisplayMode,
                       CGDirectDisplayID, CGDisplayModeRef, CFDictionaryRef)

// Modalità display (macOS-only)
MOSAIC_CG_DISPLAY_STUB(size_t, CGDisplayModeGetWidth, CGDisplayModeRef)
MOSAIC_CG_DISPLAY_STUB(size_t, CGDisplayModeGetHeight, CGDisplayModeRef)
MOSAIC_CG_DISPLAY_STUB(size_t, CGDisplayModeGetPixelWidth, CGDisplayModeRef)
MOSAIC_CG_DISPLAY_STUB(size_t, CGDisplayModeGetPixelHeight, CGDisplayModeRef)
MOSAIC_CG_DISPLAY_STUB(double, CGDisplayModeGetRefreshRate, CGDisplayModeRef)
MOSAIC_CG_DISPLAY_STUB(CFStringRef, CGDisplayModeCopyPixelEncoding, CGDisplayModeRef)
MOSAIC_CG_DISPLAY_STUB(CGDisplayModeRef, CGDisplayModeRetain, CGDisplayModeRef)
MOSAIC_CG_DISPLAY_STUB(void, CGDisplayModeRelease, CGDisplayModeRef)
MOSAIC_CG_DISPLAY_STUB(CFTypeID, CGDisplayModeGetTypeID)

// Reconfiguration callback (macOS-only) — il mancante che ha innescato lo shim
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

// Spazio colore e UUID display
__attribute__((visibility("default")))
CGColorSpaceRef CGDisplayCopyColorSpace(CGDirectDisplayID display) {
    (void)display;
    return NULL;
}
__attribute__((visibility("default")))
CFUUIDRef CGDisplayCreateUUIDFromDisplayID(CGDirectDisplayID display) {
    (void)display;
    return NULL;
}

// Eventi mouse/tastiera (CGEvent*, macOS-only)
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

// Cursore e associazione mouse
MOSAIC_CG_EVENT_VOID_STUB(CGAssociateMouseAndMouseCursorPosition, Boolean)
MOSAIC_CG_EVENT_VOID_STUB(CGWarpMouseCursorPosition, CGPoint)
MOSAIC_CG_EVENT_VOID_STUB(CGDisplayMoveCursorToPoint, CGDirectDisplayID, CGPoint)
MOSAIC_CG_EVENT_VOID_STUB(CGDisplayHideCursor, CGDirectDisplayID)
MOSAIC_CG_EVENT_VOID_STUB(CGDisplayShowCursor, CGDirectDisplayID)
MOSAIC_CG_EVENT_VOID_STUB(CGSetLocalEventsSuppressionInterval, CFTimeInterval)
MOSAIC_CG_EVENT_VOID_STUB(CGGetLastMouseDelta, int32_t*, int32_t*)

// Sorgenti eventi
// CGEventSourceCreate è un handle opaco per GLFW: all'init valuta solo
// != NULL (glfwInit fallisce se NULL), quindi ritorna un indirizzo valido
// che non viene mai dereferenziato.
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
MOSAIC_CG_EVENT_VOID_STUB(CGEventKeyboardSetUnicodeString,
                          CGEventRef, UniCharCount, const UniChar*)
MOSAIC_CG_EVENT_VOID_STUB(CGEventGetUnicodeString,
                          CGEventRef, UniCharCount, UniCharCount*, UniChar*)
MOSAIC_CG_EVENT_NULL_STUB(CFMachPortRef, CGEventTapCreate,
                          CGEventTapLocation, CGEventTapPlacement,
                          CGEventTapOptions, CGEventType,
                          CGEventTapCallBack, void*)
MOSAIC_CG_EVENT_VOID_STUB(CGEventTapEnable, CFMachPortRef, Boolean)


// ===== GENERATED-STUB-BLOCK-BEGIN =====
/* ---- funzioni stub (generate) ---- */
__attribute__((used, visibility("default"))) void* CGAcquireDisplayFadeReservation(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDirectDisplayCopyCurrentMetalDevice(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayCreateImage(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayFade(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayGammaTableCapacity(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayIDToOpenGLDisplayMask(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayIsBuiltin(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayMirrorsDisplay(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayModeGetIOFlags(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayModelNumber(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayRotation(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayScreenSize(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayStreamCreate(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayStreamGetRunLoopSource(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayStreamStart(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayStreamStop(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayStreamUpdateGetRects(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayUnitNumber(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayUsesForceToGray(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGDisplayVendorNumber(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGEventCreateData(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGEventCreateFromData(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGFontRenderingGetFontSmoothingDisabled(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGGetDisplayTransferByTable(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGOpenGLDisplayMaskToDisplayID(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGPreflightScreenCaptureAccess(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGReleaseDisplayFadeReservation(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGRequestScreenCaptureAccess(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGSMainConnectionID(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGSSetDenyWindowServerConnections(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGSSetWindowAlpha(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGSSetWindowCaptureExcludeShape(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGSSetWindowTransform(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGSSetWindowWarp(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGSetDisplayTransferByTable(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGWindowListCopyWindowInfo(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGWindowListCreateDescriptionFromArray(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGWindowListCreateImage(void) { return 0; }
__attribute__((used, visibility("default"))) void* CGWindowListCreateImageFromArray(void) { return 0; }
/* ---- costanti stub (generate) ---- */
__attribute__((used, visibility("default"))) void* const _CGSDefaultConnection = 0;
__attribute__((used, visibility("default"))) void* const kCGDisplayStreamColorSpace = 0;
__attribute__((used, visibility("default"))) void* const kCGDisplayStreamDestinationRect = 0;
__attribute__((used, visibility("default"))) void* const kCGDisplayStreamMinimumFrameTime = 0;
__attribute__((used, visibility("default"))) void* const kCGDisplayStreamPreserveAspectRatio = 0;
__attribute__((used, visibility("default"))) void* const kCGDisplayStreamShowCursor = 0;
__attribute__((used, visibility("default"))) void* const kCGWindowBounds = 0;
__attribute__((used, visibility("default"))) void* const kCGWindowIsOnscreen = 0;
__attribute__((used, visibility("default"))) void* const kCGWindowLayer = 0;
__attribute__((used, visibility("default"))) void* const kCGWindowName = 0;
__attribute__((used, visibility("default"))) void* const kCGWindowNumber = 0;
__attribute__((used, visibility("default"))) void* const kCGWindowOwnerName = 0;
__attribute__((used, visibility("default"))) void* const kCGWindowOwnerPID = 0;
// ===== GENERATED-STUB-BLOCK-END =====
