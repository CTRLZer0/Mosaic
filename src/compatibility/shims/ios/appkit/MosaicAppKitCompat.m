/*
 * Mosaic — AppKit compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS AppKit and macOS UI compatibility shim.
 * Changelog:
 * - 2026-08-27 — moved from the app-extension tree into the shared compatibility layer.
 * - 2026-08-27 — add the NSResponder base class for AppKit guests.
 * - 2026-08-27 — expose the AppKit image-compression property key.
 * - 2026-08-28 — add the symbol-image configuration surface required by Qt 6.
 * - 2026-08-28 — add the print-layout class required by Qt 6 PrintSupport.
 * - 2026-08-28 — expose the Cocoa accessibility application role required by Qt.
 * - 2026-08-28 — expose the Cocoa accessibility raise action required by Qt.
 * - 2026-08-28 — expose the Cocoa accessibility search-field subrole required by Qt.
 * - 2026-08-28 — cover the remaining Qt Cocoa accessibility constants.
 * - 2026-08-28 — expose the modal-panel run-loop mode required by Qt Cocoa.
 * - 2026-08-28 — implement the Qt Cocoa theme color and application lifecycle subset.
 */

#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Metal/Metal.h>
#import <OpenGLES/EAGL.h>
#import <ImageIO/ImageIO.h>
#import <QuartzCore/CAMetalLayer.h>
#import <objc/message.h>
#import "MosaicAppKitCompatPrivate.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <objc/runtime.h>

@protocol NSApplicationDelegate <NSObject>
@optional
- (void)applicationDidFinishLaunching:(NSNotification*)notification;
@end
@class NSCoder;
@class NSEvent;
@class NSMenu;
@class NSUndoManager;
@class NSWindow;

typedef NSUInteger NSWindowStyleMask;
typedef NSUInteger NSBackingStoreType;
typedef NSUInteger NSEventType;
typedef NSUInteger NSEventGestureAxis;
enum {
    NSEventTypeLeftMouseDown = 1,
    NSEventTypeLeftMouseUp = 2,
    NSEventTypeRightMouseDown = 3,
    NSEventTypeRightMouseUp = 4,
    NSEventTypeMouseMoved = 5,
    NSEventTypeLeftMouseDragged = 6,
    NSEventTypeRightMouseDragged = 7,
    NSEventTypeMouseEntered = 8,
    NSEventTypeMouseExited = 9,
    NSEventTypeKeyDown = 10,
    NSEventTypeKeyUp = 11,
    NSEventTypeFlagsChanged = 12,
    NSEventTypeScrollWheel = 22,
    NSEventTypeApplicationDefined = 15,
    NSEventTypeOtherMouseDown = 25,
    NSEventTypeOtherMouseUp = 26,
    NSEventTypeOtherMouseDragged = 27,
};

@class NSApplication;
NSApplication* NSApp = nil;
const CGPoint NSZeroPoint = {0.0, 0.0};

static NSMutableDictionary* MosaicWindowState;
static NSMutableArray<NSDictionary*>* MosaicViews;
static volatile BOOL MosaicApplicationRunning = NO;
@class NSView;
static NSView* MosaicEventView;
@class NSWindow;
static NSWindow* MosaicEventWindow;
static NSUInteger MosaicInputOffset = 0;
static NSMutableData* MosaicInputRemainder;
static BOOL MosaicLoggedInput = NO;
static CGPoint MosaicLastEventLocation = {0.0, 0.0};
static void MosaicPollInputEvents(void);
static char MosaicApplicationMenuKey;

// GLFW exposes an NSOpenGLContext to the guest, while iOS only offers EAGL.
// Keep a small off-screen OpenGL ES target behind that object. The
// compatibility framework exports the state hooks below; MosaicMacOSCompat's
// gl* entry points forward into the same target and flushBuffer publishes an
// atomic PNG in the shared app-group container for the host UI.
typedef unsigned int MosaicGLenum;
typedef unsigned int MosaicGLuint;
typedef int MosaicGLint;
typedef int MosaicGLsizei;
typedef unsigned int MosaicGLbitfield;
typedef void MosaicGLvoid;

static EAGLContext* MosaicEAGLContext;
static MosaicGLuint MosaicFramebuffer;
static MosaicGLuint MosaicColorTexture;
static int MosaicFramebufferWidth = 1400;
static int MosaicFramebufferHeight = 900;
static BOOL MosaicFramebufferReady = NO;
static CFAbsoluteTime MosaicLastFrameTime = 0;
// flushBuffer is also the guest's swap point.  A desktop guest can otherwise
// render an uncapped loop while the iOS host is still encoding the previous
// image, which needlessly saturates the CPU/GPU and overheats the device.
// Pace the producer at the rate the streamed surface can actually display.
static const CFTimeInterval MosaicFrameInterval = 1.0 / 12.0;
static uint8_t* MosaicReadbackPixels;
static uint8_t* MosaicReadbackFlipRow;
static size_t MosaicReadbackCapacity;
static size_t MosaicReadbackRowCapacity;
static uint8_t* MosaicEncodePixels;
static size_t MosaicEncodeCapacity;
static volatile int32_t MosaicFrameEncodeBusy = 0;
static uint64_t MosaicLastPixelHash;
static BOOL MosaicLastPixelHashValid = NO;
static BOOL MosaicLoggedContextState = NO;
static BOOL MosaicLoggedFlush = NO;
static BOOL MosaicLoggedFrameSkip = NO;
static BOOL MosaicLoggedFramePublish = NO;
static BOOL MosaicLoggedThermalThrottle = NO;
static NSString* MosaicFramePath(void);

static void MosaicLogOpenGLState(const char* message) {
    fprintf(stderr, "[MosaicOpenGL] %s\n", message);
    fflush(stderr);
}

static void MosaicEncodeAndPublishFrame(const uint8_t* pixels, size_t byteCount,
                                        size_t rowBytes) {
    if (pixels == NULL || byteCount == 0) {
        return;
    }
    // OpenGL's origin is bottom-left; UIKit/CGImage expects top-left.
    if (MosaicReadbackRowCapacity < rowBytes) {
        uint8_t* row = (uint8_t*)realloc(MosaicReadbackFlipRow, rowBytes);
        if (row != NULL) {
            MosaicReadbackFlipRow = row;
            MosaicReadbackRowCapacity = rowBytes;
        }
    }
    if (MosaicReadbackFlipRow != NULL) {
        for (int y = 0; y < MosaicFramebufferHeight / 2; ++y) {
            uint8_t* top = (uint8_t*)pixels + (size_t)y * rowBytes;
            uint8_t* bottom = (uint8_t*)pixels +
                (size_t)(MosaicFramebufferHeight - y - 1) * rowBytes;
            memcpy(MosaicReadbackFlipRow, top, rowBytes);
            memcpy(top, bottom, rowBytes);
            memcpy(bottom, MosaicReadbackFlipRow, rowBytes);
        }
    }
    CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, pixels,
                                                               byteCount, NULL);
    CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
    CGImageRef image = provider != NULL && colorSpace != NULL
        ? CGImageCreate(MosaicFramebufferWidth, MosaicFramebufferHeight, 8, 32, rowBytes,
                        colorSpace, kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big,
                        provider, NULL, false, kCGRenderingIntentDefault)
        : NULL;
    NSMutableData* png = [NSMutableData data];
    CGImageDestinationRef destination = image != NULL
        ? CGImageDestinationCreateWithData((__bridge CFMutableDataRef)png,
                                            CFSTR("public.png"), 1, NULL)
        : NULL;
    if (destination != NULL) {
        CGImageDestinationAddImage(destination, image, NULL);
        if (CGImageDestinationFinalize(destination)) {
            NSString* path = MosaicFramePath();
            NSData* pngData = [png copy];
            if ([pngData writeToFile:path atomically:YES]) {
                if (!MosaicLoggedFramePublish) {
                    MosaicLoggedFramePublish = YES;
                    char message[512];
                    snprintf(message, sizeof(message), "frame PNG published: %s",
                             path.fileSystemRepresentation);
                    MosaicLogOpenGLState(message);
                }
                fprintf(stdout, "__MOSAIC_FRAME__%s\n", path.fileSystemRepresentation);
                fflush(stdout);
            } else if (!MosaicLoggedFramePublish) {
                MosaicLoggedFramePublish = YES;
                MosaicLogOpenGLState("frame PNG write failed");
            }
        } else if (!MosaicLoggedFramePublish) {
            MosaicLoggedFramePublish = YES;
            MosaicLogOpenGLState("frame PNG encoding failed");
        }
        CFRelease(destination);
    } else if (!MosaicLoggedFramePublish) {
        MosaicLoggedFramePublish = YES;
        MosaicLogOpenGLState("frame PNG destination creation failed");
    }
    if (image != NULL) CFRelease(image);
    if (colorSpace != NULL) CGColorSpaceRelease(colorSpace);
    if (provider != NULL) CGDataProviderRelease(provider);
}

__attribute__((visibility("default")))
void* MosaicOpenGLESResolve(const char* name) {
    static void* handle;
    if (handle == NULL) {
        handle = dlopen("/System/Library/Frameworks/OpenGLES.framework/OpenGLES",
                       RTLD_LAZY | RTLD_LOCAL);
    }
    return handle == NULL || name == NULL ? NULL : dlsym(handle, name);
}

static void MosaicSetCurrentOpenGLTarget(void) {
    if (MosaicEAGLContext == nil) {
        MosaicEAGLContext = [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES3];
        if (MosaicEAGLContext == nil) {
            MosaicEAGLContext = [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES2];
        }
        if (MosaicEAGLContext == nil && !MosaicLoggedContextState) {
            MosaicLoggedContextState = YES;
            MosaicLogOpenGLState("EAGLContext creation failed for OpenGLES 3 and 2");
        }
    }
    if (MosaicEAGLContext != nil) {
        [EAGLContext setCurrentContext:MosaicEAGLContext];
    }
}

static void MosaicCreateFramebufferIfNeeded(void) {
    if (MosaicFramebufferReady || MosaicEAGLContext == nil) {
        return;
    }
    typedef void (*GenProc)(MosaicGLsizei, MosaicGLuint*);
    typedef void (*BindProc)(MosaicGLenum, MosaicGLuint);
    typedef void (*TexParamProc)(MosaicGLenum, MosaicGLenum, MosaicGLint);
    typedef void (*TexImageProc)(MosaicGLenum, MosaicGLint, MosaicGLint,
                                 MosaicGLsizei, MosaicGLsizei, MosaicGLint,
                                 MosaicGLenum, MosaicGLenum, const MosaicGLvoid*);
    typedef void (*FramebufferTextureProc)(MosaicGLenum, MosaicGLenum,
                                           MosaicGLenum, MosaicGLuint, MosaicGLint);
    typedef MosaicGLenum (*CheckFramebufferProc)(MosaicGLenum);
    GenProc genFramebuffers = (GenProc)MosaicOpenGLESResolve("glGenFramebuffers");
    BindProc bindFramebuffer = (BindProc)MosaicOpenGLESResolve("glBindFramebuffer");
    GenProc genTextures = (GenProc)MosaicOpenGLESResolve("glGenTextures");
    BindProc bindTexture = (BindProc)MosaicOpenGLESResolve("glBindTexture");
    TexParamProc texParameteri = (TexParamProc)MosaicOpenGLESResolve("glTexParameteri");
    TexImageProc texImage2D = (TexImageProc)MosaicOpenGLESResolve("glTexImage2D");
    FramebufferTextureProc framebufferTexture2D =
        (FramebufferTextureProc)MosaicOpenGLESResolve("glFramebufferTexture2D");
    CheckFramebufferProc checkFramebuffer =
        (CheckFramebufferProc)MosaicOpenGLESResolve("glCheckFramebufferStatus");
    if (genFramebuffers == NULL || bindFramebuffer == NULL || genTextures == NULL ||
        bindTexture == NULL || texParameteri == NULL || texImage2D == NULL ||
        framebufferTexture2D == NULL) {
        if (!MosaicLoggedFrameSkip) {
            MosaicLoggedFrameSkip = YES;
            MosaicLogOpenGLState("OpenGLES framebuffer entry points unavailable");
        }
        return;
    }

    // GL_FRAMEBUFFER/GL_COLOR_ATTACHMENT0/GL_TEXTURE_2D/GL_RGBA/
    // GL_UNSIGNED_BYTE and texture filter constants.
    genFramebuffers(1, &MosaicFramebuffer);
    bindFramebuffer(0x8D40, MosaicFramebuffer);
    genTextures(1, &MosaicColorTexture);
    bindTexture(0x0DE1, MosaicColorTexture);
    texParameteri(0x0DE1, 0x2801, 0x2601);
    texParameteri(0x0DE1, 0x2800, 0x2601);
    texImage2D(0x0DE1, 0, 0x1908, MosaicFramebufferWidth,
               MosaicFramebufferHeight, 0, 0x1908, 0x1401, NULL);
    framebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, MosaicColorTexture, 0);
    const MosaicGLenum status = checkFramebuffer != NULL ? checkFramebuffer(0x8D40) : 0x8CD5;
    MosaicFramebufferReady = status == 0x8CD5; // GL_FRAMEBUFFER_COMPLETE
    if (!MosaicLoggedContextState) {
        MosaicLoggedContextState = YES;
        char message[128];
        snprintf(message, sizeof(message), "EAGL framebuffer %s (status=0x%04x)",
                 MosaicFramebufferReady ? "ready" : "incomplete", status);
        MosaicLogOpenGLState(message);
    }
}

__attribute__((visibility("default")))
void MosaicOpenGLContextMakeCurrent(void* context) {
    (void)context;
    MosaicSetCurrentOpenGLTarget();
    MosaicCreateFramebufferIfNeeded();
    if (!MosaicFramebufferReady && !MosaicLoggedFrameSkip) {
        MosaicLoggedFrameSkip = YES;
        MosaicLogOpenGLState("makeCurrentContext has no drawable framebuffer");
    }
    if (!MosaicFramebufferReady) {
        return;
    }
    typedef void (*BindProc)(MosaicGLenum, MosaicGLuint);
    typedef void (*ViewportProc)(MosaicGLint, MosaicGLint, MosaicGLsizei, MosaicGLsizei);
    BindProc bindFramebuffer = (BindProc)MosaicOpenGLESResolve("glBindFramebuffer");
    ViewportProc viewport = (ViewportProc)MosaicOpenGLESResolve("glViewport");
    if (bindFramebuffer != NULL) {
        bindFramebuffer(0x8D40, MosaicFramebuffer);
    }
    if (viewport != NULL) {
        viewport(0, 0, MosaicFramebufferWidth, MosaicFramebufferHeight);
    }
}

__attribute__((visibility("default")))
unsigned int MosaicOpenGLDefaultFramebuffer(void) {
    return MosaicFramebuffer;
}

static NSString* MosaicFramePath(void) {
    const char* rawKey = getenv("MOSAIC_GUEST_FRAME_KEY");
    NSString* key = [NSString stringWithUTF8String:rawKey ?: ""];
    if (key.length == 0) {
        key = [NSString stringWithFormat:@"pid-%d", getpid()];
    }
    // requestID is generated by Mosaic and contains only UUID-safe characters;
    // keep a defensive filter here because this path is written by a guest.
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* safe = [NSMutableString string];
    for (NSUInteger index = 0; index < key.length; ++index) {
        unichar character = [key characterAtIndex:index];
        if ([allowed characterIsMember:character]) {
            [safe appendFormat:@"%C", character];
        }
    }
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:@"group.dev.mosaic.shared"];
    if (groupURL == nil) {
        if (!MosaicLoggedFramePublish) {
            MosaicLoggedFramePublish = YES;
            MosaicLogOpenGLState("shared app-group unavailable; using extension temporary directory");
        }
        return [NSTemporaryDirectory() stringByAppendingPathComponent:
            [NSString stringWithFormat:@"mosaic-%@.png", safe]];
    }
    NSURL* frameDirectory = [groupURL URLByAppendingPathComponent:
        @"MosaicRunner/frames" isDirectory:YES];
    [NSFileManager.defaultManager createDirectoryAtURL:frameDirectory
                            withIntermediateDirectories:YES attributes:nil error:nil];
    return [frameDirectory.path stringByAppendingPathComponent:
        [NSString stringWithFormat:@"%@.png", safe]];
}

static NSString* MosaicSafeGuestKey(void) {
    const char* rawKey = getenv("MOSAIC_GUEST_FRAME_KEY");
    NSString* key = [NSString stringWithUTF8String:rawKey ?: ""];
    if (key.length == 0) {
        key = [NSString stringWithFormat:@"pid-%d", getpid()];
    }
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* safe = [NSMutableString string];
    for (NSUInteger index = 0; index < key.length; ++index) {
        unichar character = [key characterAtIndex:index];
        if ([allowed characterIsMember:character]) {
            [safe appendFormat:@"%C", character];
        }
    }
    return safe;
}

static NSString* MosaicInputPath(void) {
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:@"group.dev.mosaic.shared"];
    if (groupURL == nil) {
        return nil;
    }
    NSURL* directoryURL = [groupURL URLByAppendingPathComponent:
        @"MosaicRunner/input" isDirectory:YES];
    return [[directoryURL URLByAppendingPathComponent:MosaicSafeGuestKey()]
        URLByAppendingPathExtension:@"jsonl"].path;
}

static void MosaicPublishFramebuffer(void) {
    // Drain host touch/mouse/keyboard events before publishing this frame so
    // GLFW sees them in the same iteration as the guest draw call.
    MosaicPollInputEvents();
    if (!MosaicFramebufferReady || MosaicEAGLContext == nil) {
        if (!MosaicLoggedFrameSkip) {
            MosaicLoggedFrameSkip = YES;
            MosaicLogOpenGLState("flush skipped: drawable framebuffer is not ready");
        }
        return;
    }
    CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();
    CFTimeInterval frameInterval = MosaicFrameInterval;
    if (@available(iOS 11.0, *)) {
        NSProcessInfoThermalState thermalState = NSProcessInfo.processInfo.thermalState;
        if (thermalState == NSProcessInfoThermalStateSerious) {
            frameInterval = 1.0 / 8.0;
        } else if (thermalState == NSProcessInfoThermalStateCritical) {
            frameInterval = 1.0 / 4.0;
        }
        if (frameInterval != MosaicFrameInterval && !MosaicLoggedThermalThrottle) {
            MosaicLoggedThermalThrottle = YES;
            MosaicLogOpenGLState("thermal state elevated; frame stream throttled");
        }
    }
    if (MosaicLastFrameTime > 0.0) {
        CFTimeInterval remaining = frameInterval - (now - MosaicLastFrameTime);
        if (remaining > 0.0) {
            usleep((useconds_t)(remaining * 1000000.0));
            now = CFAbsoluteTimeGetCurrent();
        }
    }
    if (MosaicLastFrameTime > 0.0 && now - MosaicLastFrameTime < frameInterval) {
        return;
    }
    MosaicLastFrameTime = now;

    typedef void (*BindProc)(MosaicGLenum, MosaicGLuint);
    typedef void (*ReadPixelsProc)(MosaicGLint, MosaicGLint, MosaicGLsizei,
                                   MosaicGLsizei, MosaicGLenum, MosaicGLenum,
                                   MosaicGLvoid*);
    BindProc bindFramebuffer = (BindProc)MosaicOpenGLESResolve("glBindFramebuffer");
    ReadPixelsProc readPixels = (ReadPixelsProc)MosaicOpenGLESResolve("glReadPixels");
    if (bindFramebuffer == NULL || readPixels == NULL) {
        if (!MosaicLoggedFrameSkip) {
            MosaicLoggedFrameSkip = YES;
            MosaicLogOpenGLState("flush skipped: glBindFramebuffer/glReadPixels unavailable");
        }
        return;
    }
    [EAGLContext setCurrentContext:MosaicEAGLContext];
    bindFramebuffer(0x8D40, MosaicFramebuffer);
    const size_t rowBytes = (size_t)MosaicFramebufferWidth * 4;
    const size_t byteCount = rowBytes * (size_t)MosaicFramebufferHeight;
    if (MosaicReadbackCapacity < byteCount) {
        uint8_t* pixels = (uint8_t*)realloc(MosaicReadbackPixels, byteCount);
        if (pixels != NULL) {
            MosaicReadbackPixels = pixels;
            MosaicReadbackCapacity = byteCount;
        }
    }
    if (MosaicReadbackPixels == NULL) {
        if (!MosaicLoggedFrameSkip) {
            MosaicLoggedFrameSkip = YES;
            MosaicLogOpenGLState("flush skipped: framebuffer readback allocation failed");
        }
        return;
    }
    readPixels(0, 0, MosaicFramebufferWidth, MosaicFramebufferHeight,
               0x1908, 0x1401, MosaicReadbackPixels);
    // MemDBG and many native utilities redraw an unchanged desktop surface on
    // every swap. Sample the readback instead of hashing every byte; the full
    // PNG path is asynchronous and therefore never blocks the guest event loop.
    uint64_t pixelHash = 1469598103934665603ULL;
    for (size_t index = 0; index < byteCount; index += 16) {
        pixelHash ^= MosaicReadbackPixels[index];
        pixelHash *= 1099511628211ULL;
    }
    if (MosaicLastPixelHashValid && pixelHash == MosaicLastPixelHash) {
        return;
    }
    // Drop frames while one PNG is being encoded. The last hash is committed
    // only after acquiring the single in-flight slot, so a dropped update is
    // retried by the next swap.
    if (!__sync_bool_compare_and_swap(&MosaicFrameEncodeBusy, 0, 1)) {
        return;
    }
    if (MosaicEncodeCapacity < byteCount) {
        uint8_t* pixels = (uint8_t*)realloc(MosaicEncodePixels, byteCount);
        if (pixels != NULL) {
            MosaicEncodePixels = pixels;
            MosaicEncodeCapacity = byteCount;
        }
    }
    if (MosaicEncodePixels == NULL || MosaicEncodeCapacity < byteCount) {
        __sync_lock_release(&MosaicFrameEncodeBusy);
        if (!MosaicLoggedFrameSkip) {
            MosaicLoggedFrameSkip = YES;
            MosaicLogOpenGLState("flush skipped: asynchronous frame allocation failed");
        }
        return;
    }
    MosaicLastPixelHash = pixelHash;
    MosaicLastPixelHashValid = YES;
    memcpy(MosaicEncodePixels, MosaicReadbackPixels, byteCount);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        MosaicEncodeAndPublishFrame(MosaicEncodePixels, byteCount, rowBytes);
        __sync_lock_release(&MosaicFrameEncodeBusy);
    });
}

__attribute__((visibility("default")))
void MosaicOpenGLContextFlush(void* context) {
    (void)context;
    if (!MosaicLoggedFlush) {
        MosaicLoggedFlush = YES;
        MosaicLogOpenGLState("NSOpenGLContext flushBuffer received");
    }
    MosaicPublishFramebuffer();
}

__attribute__((visibility("default")))
void MosaicOpenGLContextUpdate(void* context) {
    MosaicOpenGLContextMakeCurrent(context);
}

__attribute__((visibility("default")))
void MosaicOpenGLContextSetValues(void* context, const MosaicGLint* values,
                                  NSInteger parameter) {
    (void)context;
    (void)values;
    (void)parameter;
}

// AppKit's responder root keeps the responder chain functional and forwards
// unhandled input to the next responder instead of exposing an inert class.
@interface NSResponder : MOSAICAppKitStub <NSCoding>
@property(nonatomic, weak) NSResponder* nextResponder;
- (instancetype)initWithCoder:(NSCoder*)coder;
- (void)encodeWithCoder:(NSCoder*)coder;
- (BOOL)tryToPerform:(SEL)action with:(id)object;
- (BOOL)performKeyEquivalent:(NSEvent*)event;
- (id)validRequestorForSendType:(NSPasteboardType)sendType
                     returnType:(NSPasteboardType)returnType;
- (void)mouseDown:(NSEvent*)event;
- (void)rightMouseDown:(NSEvent*)event;
- (void)otherMouseDown:(NSEvent*)event;
- (void)mouseUp:(NSEvent*)event;
- (void)rightMouseUp:(NSEvent*)event;
- (void)otherMouseUp:(NSEvent*)event;
- (void)mouseMoved:(NSEvent*)event;
- (void)mouseDragged:(NSEvent*)event;
- (void)mouseCancelled:(NSEvent*)event;
- (void)scrollWheel:(NSEvent*)event;
- (void)rightMouseDragged:(NSEvent*)event;
- (void)otherMouseDragged:(NSEvent*)event;
- (void)mouseEntered:(NSEvent*)event;
- (void)mouseExited:(NSEvent*)event;
- (void)keyDown:(NSEvent*)event;
- (void)keyUp:(NSEvent*)event;
- (void)flagsChanged:(NSEvent*)event;
- (void)tabletPoint:(NSEvent*)event;
- (void)tabletProximity:(NSEvent*)event;
- (void)cursorUpdate:(NSEvent*)event;
- (void)magnifyWithEvent:(NSEvent*)event;
- (void)rotateWithEvent:(NSEvent*)event;
- (void)swipeWithEvent:(NSEvent*)event;
- (void)beginGestureWithEvent:(NSEvent*)event;
- (void)endGestureWithEvent:(NSEvent*)event;
- (void)smartMagnifyWithEvent:(NSEvent*)event;
- (void)changeModeWithEvent:(NSEvent*)event;
- (void)touchesBeganWithEvent:(NSEvent*)event;
- (void)touchesMovedWithEvent:(NSEvent*)event;
- (void)touchesEndedWithEvent:(NSEvent*)event;
- (void)touchesCancelledWithEvent:(NSEvent*)event;
- (void)quickLookWithEvent:(NSEvent*)event;
- (void)pressureChangeWithEvent:(NSEvent*)event;
- (void)contextMenuKeyDown:(NSEvent*)event;
- (void)noResponderFor:(SEL)eventSelector;
@property(nonatomic, readonly) BOOL acceptsFirstResponder;
- (BOOL)becomeFirstResponder;
- (BOOL)resignFirstResponder;
- (void)interpretKeyEvents:(NSArray<NSEvent*>*)eventArray;
- (void)flushBufferedKeyEvents;
@property(nonatomic, strong) NSMenu* menu;
- (void)showContextHelp:(id)sender;
- (void)helpRequested:(NSEvent*)eventPtr;
- (BOOL)shouldBeTreatedAsInkEvent:(NSEvent*)event;
- (BOOL)wantsScrollEventsForSwipeTrackingOnAxis:(NSEventGestureAxis)axis;
- (BOOL)wantsForwardedScrollEventsForAxis:(NSEventGestureAxis)axis;
- (id)supplementalTargetForAction:(SEL)action sender:(id)sender;
- (void)doCommandBySelector:(SEL)selector;
- (BOOL)validateProposedFirstResponder:(NSResponder*)responder forEvent:(NSEvent*)event;
- (void)presentError:(NSError*)error
       modalForWindow:(NSWindow*)window
             delegate:(id)delegate
     didPresentSelector:(SEL)didPresentSelector
          contextInfo:(void*)contextInfo;
- (BOOL)presentError:(NSError*)error;
- (NSError*)willPresentError:(NSError*)error;
- (void)performTextFinderAction:(id)sender;
- (void)newWindowForTab:(id)sender;
- (void)showWritingTools:(id)sender;
- (BOOL)performMnemonic:(NSString*)string;
- (NSUndoManager*)undoManager;
@end

@implementation NSResponder
- (instancetype)initWithCoder:(NSCoder*)coder {
    (void)coder;
    return [super init];
}

- (void)encodeWithCoder:(NSCoder*)coder {
    (void)coder;
}

- (BOOL)tryToPerform:(SEL)action with:(id)object {
    if (action != NULL && [self respondsToSelector:action]) {
        typedef void (*MOSAICResponderAction)(id, SEL, id);
        ((MOSAICResponderAction)objc_msgSend)(self, action, object);
        return YES;
    }
    return self.nextResponder != nil
        ? [self.nextResponder tryToPerform:action with:object]
        : NO;
}

- (BOOL)performKeyEquivalent:(NSEvent*)event {
    return self.nextResponder != nil
        ? [self.nextResponder performKeyEquivalent:event]
        : NO;
}

- (id)validRequestorForSendType:(NSPasteboardType)sendType
                      returnType:(NSPasteboardType)returnType {
    return self.nextResponder != nil
        ? [self.nextResponder validRequestorForSendType:sendType returnType:returnType]
        : nil;
}

#define MOSAIC_RESPONDER_FORWARD_EVENT(name) \
- (void)name:(NSEvent*)event { \
    if (self.nextResponder != nil) [self.nextResponder name:event]; \
}

MOSAIC_RESPONDER_FORWARD_EVENT(mouseDown)
MOSAIC_RESPONDER_FORWARD_EVENT(rightMouseDown)
MOSAIC_RESPONDER_FORWARD_EVENT(otherMouseDown)
MOSAIC_RESPONDER_FORWARD_EVENT(mouseUp)
MOSAIC_RESPONDER_FORWARD_EVENT(rightMouseUp)
MOSAIC_RESPONDER_FORWARD_EVENT(otherMouseUp)
MOSAIC_RESPONDER_FORWARD_EVENT(mouseMoved)
MOSAIC_RESPONDER_FORWARD_EVENT(mouseDragged)
MOSAIC_RESPONDER_FORWARD_EVENT(mouseCancelled)
MOSAIC_RESPONDER_FORWARD_EVENT(scrollWheel)
MOSAIC_RESPONDER_FORWARD_EVENT(rightMouseDragged)
MOSAIC_RESPONDER_FORWARD_EVENT(otherMouseDragged)
MOSAIC_RESPONDER_FORWARD_EVENT(mouseEntered)
MOSAIC_RESPONDER_FORWARD_EVENT(mouseExited)
MOSAIC_RESPONDER_FORWARD_EVENT(keyDown)
MOSAIC_RESPONDER_FORWARD_EVENT(keyUp)
MOSAIC_RESPONDER_FORWARD_EVENT(flagsChanged)
MOSAIC_RESPONDER_FORWARD_EVENT(tabletPoint)
MOSAIC_RESPONDER_FORWARD_EVENT(tabletProximity)
MOSAIC_RESPONDER_FORWARD_EVENT(cursorUpdate)
MOSAIC_RESPONDER_FORWARD_EVENT(magnifyWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(rotateWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(swipeWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(beginGestureWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(endGestureWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(smartMagnifyWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(changeModeWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(touchesBeganWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(touchesMovedWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(touchesEndedWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(touchesCancelledWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(quickLookWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(pressureChangeWithEvent)
MOSAIC_RESPONDER_FORWARD_EVENT(contextMenuKeyDown)
MOSAIC_RESPONDER_FORWARD_EVENT(helpRequested)
#undef MOSAIC_RESPONDER_FORWARD_EVENT

- (void)noResponderFor:(SEL)eventSelector {
    (void)eventSelector;
}

- (BOOL)acceptsFirstResponder { return NO; }
- (BOOL)becomeFirstResponder { return YES; }
- (BOOL)resignFirstResponder { return YES; }
- (void)interpretKeyEvents:(NSArray<NSEvent*>*)eventArray {
    (void)eventArray;
}
- (void)flushBufferedKeyEvents {}
- (void)showContextHelp:(id)sender {
    if (self.nextResponder != nil) [self.nextResponder showContextHelp:sender];
}
- (BOOL)shouldBeTreatedAsInkEvent:(NSEvent*)event {
    (void)event;
    return NO;
}
- (BOOL)wantsScrollEventsForSwipeTrackingOnAxis:(NSEventGestureAxis)axis {
    (void)axis;
    return NO;
}
- (BOOL)wantsForwardedScrollEventsForAxis:(NSEventGestureAxis)axis {
    (void)axis;
    return NO;
}
- (id)supplementalTargetForAction:(SEL)action sender:(id)sender {
    (void)action;
    (void)sender;
    return nil;
}
- (void)doCommandBySelector:(SEL)selector {
    if (selector != NULL && [self respondsToSelector:selector]) {
        typedef void (*MOSAICResponderCommand)(id, SEL, id);
        ((MOSAICResponderCommand)objc_msgSend)(self, selector, nil);
    } else if (self.nextResponder != nil) {
        [self.nextResponder doCommandBySelector:selector];
    }
}
- (BOOL)validateProposedFirstResponder:(NSResponder*)responder forEvent:(NSEvent*)event {
    return self.nextResponder != nil
        ? [self.nextResponder validateProposedFirstResponder:responder forEvent:event]
        : YES;
}
- (void)presentError:(NSError*)error
       modalForWindow:(NSWindow*)window
             delegate:(id)delegate
     didPresentSelector:(SEL)didPresentSelector
          contextInfo:(void*)contextInfo {
    if (self.nextResponder != nil) {
        [self.nextResponder presentError:error
                           modalForWindow:window
                                 delegate:delegate
                         didPresentSelector:didPresentSelector
                              contextInfo:contextInfo];
    }
}
- (BOOL)presentError:(NSError*)error {
    return self.nextResponder != nil ? [self.nextResponder presentError:error] : NO;
}
- (NSError*)willPresentError:(NSError*)error { return error; }
- (void)performTextFinderAction:(id)sender {
    if (self.nextResponder != nil) [self.nextResponder performTextFinderAction:sender];
}
- (void)newWindowForTab:(id)sender {
    if (self.nextResponder != nil) [self.nextResponder newWindowForTab:sender];
}
- (void)showWritingTools:(id)sender {
    if (self.nextResponder != nil) [self.nextResponder showWritingTools:sender];
}
- (BOOL)performMnemonic:(NSString*)string {
    (void)string;
    return NO;
}
- (NSUndoManager*)undoManager {
    return self.nextResponder != nil ? [self.nextResponder undoManager] : nil;
}
@end

static void MosaicPublishUI(void) {
    if (MosaicWindowState == nil) {
        return;
    }
    NSMutableDictionary* state = [MosaicWindowState mutableCopy];
    state[@"views"] = MosaicViews ?: @[];
    NSError* error = nil;
    NSData* data = [NSJSONSerialization dataWithJSONObject:state options:0 error:&error];
    if (data == nil || error != nil) {
        return;
    }
    NSString* json = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    fprintf(stdout, "__MOSAIC_UI__%s\n", json.UTF8String);
    fflush(stdout);
}

@interface NSView : NSResponder
@property(nonatomic, assign) CGRect frame;
@property(nonatomic, assign, getter=isHidden) BOOL hidden;
@property(nonatomic, assign) BOOL wantsLayer;
@property(nonatomic, strong) id layer;
@property(nonatomic, weak) NSView* superview;
@property(nonatomic, copy) NSArray<NSView*>* subviews;
- (instancetype)initWithFrame:(CGRect)frame;
- (void)addSubview:(NSView*)view;
- (void)setFrameOrigin:(CGPoint)origin;
- (void)setFrameSize:(CGSize)size;
- (void)setNeedsDisplay:(BOOL)needsDisplay;
- (void)displayIfNeeded;
- (void)interpretKeyEvents:(NSArray*)events;
- (void)insertText:(id)string replacementRange:(NSRange)replacementRange;
- (CGRect)bounds;
- (void)setBounds:(CGRect)bounds;
- (CGPoint)convertPoint:(CGPoint)point fromView:(NSView*)view;
- (CGPoint)convertPoint:(CGPoint)point toView:(NSView*)view;
- (CGRect)convertRectToBacking:(CGRect)rect;
- (NSDictionary*)mosaicDescription;
@end

@implementation NSView
- (instancetype)initWithFrame:(CGRect)frame {
    self = [super init];
    if (self) {
        _frame = frame;
        _subviews = @[];
    }
    return self;
}

- (void)setWantsLayer:(BOOL)wantsLayer {
    _wantsLayer = wantsLayer;
    if (!wantsLayer || self.layer != nil) {
        return;
    }
    // Qt creates Cocoa views before it knows which renderer will be selected.
    // Give layer-backed views a real Metal layer so both Qt Quick/RHI and
    // Cocoa OpenGL paths have a native drawable contract to query.
    CAMetalLayer* metalLayer = [CAMetalLayer layer];
    metalLayer.device = MTLCreateSystemDefaultDevice();
    metalLayer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    metalLayer.framebufferOnly = NO;
    metalLayer.frame = self.bounds;
    metalLayer.drawableSize = CGSizeMake(self.bounds.size.width,
                                         self.bounds.size.height);
    self.layer = metalLayer;
}

- (void)setFrame:(CGRect)frame {
    _frame = frame;
    if ([self.layer isKindOfClass:[CAMetalLayer class]]) {
        CAMetalLayer* metalLayer = (CAMetalLayer*)self.layer;
        metalLayer.frame = self.bounds;
        metalLayer.drawableSize = CGSizeMake(frame.size.width, frame.size.height);
    }
    MosaicPublishUI();
}

- (NSDictionary*)mosaicDescription {
    return @{
        @"type": @"view",
        @"x": @(self.frame.origin.x),
        @"y": @(self.frame.origin.y),
        @"width": @(self.frame.size.width),
        @"height": @(self.frame.size.height),
    };
}

- (void)addSubview:(NSView*)view {
    if (view == nil) {
        return;
    }
    if (MosaicViews == nil) {
        MosaicViews = [NSMutableArray array];
    }
    view.superview = self;
    view.nextResponder = self;
    self.subviews = [self.subviews arrayByAddingObject:view];
    [MosaicViews addObject:[view mosaicDescription]];
    MosaicPublishUI();
}

- (void)setFrameOrigin:(CGPoint)origin {
    self.frame = CGRectMake(origin.x, origin.y, self.frame.size.width, self.frame.size.height);
    MosaicPublishUI();
}

- (void)setFrameSize:(CGSize)size {
    self.frame = CGRectMake(self.frame.origin.x, self.frame.origin.y, size.width, size.height);
    MosaicPublishUI();
}

- (CGRect)bounds {
    return CGRectMake(0, 0, self.frame.size.width, self.frame.size.height);
}

- (void)setBounds:(CGRect)bounds {
    self.frame = CGRectMake(self.frame.origin.x, self.frame.origin.y,
                            bounds.size.width, bounds.size.height);
    MosaicPublishUI();
}

- (CGRect)convertRectToBacking:(CGRect)rect {
    // The guest drawable is rendered at one point per pixel.  Returning an
    // identity conversion keeps GLFW's framebuffer query non-zero without
    // inventing a scale that would make the off-screen target inconsistent.
    return rect;
}

- (CGPoint)convertPoint:(CGPoint)point fromView:(NSView*)view {
    // GLFW sends window coordinates (fromView:nil) to its content view. The
    // compatibility window has no title-bar offset, so that conversion is an
    // identity. For a non-nil sibling, account for the two simple frame
    // origins used by the bridge rather than returning the generic zero value.
    if (view == nil || view == self) {
        return point;
    }
    CGPoint fromOrigin = view.frame.origin;
    CGPoint toOrigin = self.frame.origin;
    return CGPointMake(point.x + fromOrigin.x - toOrigin.x,
                       point.y + fromOrigin.y - toOrigin.y);
}

- (CGPoint)convertPoint:(CGPoint)point toView:(NSView*)view {
    if (view == nil || view == self) {
        return point;
    }
    CGPoint fromOrigin = self.frame.origin;
    CGPoint toOrigin = view.frame.origin;
    return CGPointMake(point.x + fromOrigin.x - toOrigin.x,
                       point.y + fromOrigin.y - toOrigin.y);
}

- (void)setNeedsDisplay:(BOOL)needsDisplay { (void)needsDisplay; }
- (void)displayIfNeeded {}
- (void)interpretKeyEvents:(NSArray*)events {
    for (id event in events) {
        NSString* characters = [event respondsToSelector:@selector(characters)]
            ? [event valueForKey:@"characters"] : nil;
        if (characters.length > 0 && [self respondsToSelector:
                                      @selector(insertText:replacementRange:)]) {
            [self insertText:characters replacementRange:NSMakeRange(NSNotFound, 0)];
        }
    }
}
- (void)insertText:(id)string replacementRange:(NSRange)replacementRange {
    (void)string;
    (void)replacementRange;
}
@end

@interface NSTextField : NSView
@property(nonatomic, copy) NSString* stringValue;
@property(nonatomic, assign) NSUInteger alignment;
+ (instancetype)labelWithString:(NSString*)string;
@end

@implementation NSTextField
+ (instancetype)labelWithString:(NSString*)string {
    NSTextField* field = [[self alloc] initWithFrame:CGRectZero];
    field.stringValue = string;
    return field;
}

- (NSDictionary*)mosaicDescription {
    return @{
        @"type": @"label",
        @"text": self.stringValue ?: @"",
        @"alignment": @(self.alignment),
        @"x": @(self.frame.origin.x),
        @"y": @(self.frame.origin.y),
        @"width": @(self.frame.size.width),
        @"height": @(self.frame.size.height),
    };
}
@end

@interface NSButton : NSView
@property(nonatomic, copy) NSString* title;
@property(nonatomic, strong) id target;
@property(nonatomic, assign) SEL action;
+ (instancetype)buttonWithTitle:(NSString*)title target:(id)target action:(SEL)action;
- (void)performClick:(id)sender;
@end

@implementation NSButton
+ (instancetype)buttonWithTitle:(NSString*)title target:(id)target action:(SEL)action {
    NSButton* button = [[self alloc] initWithFrame:CGRectZero];
    button.title = title;
    button.target = target;
    button.action = action;
    return button;
}

- (NSDictionary*)mosaicDescription {
    return @{
        @"type": @"button",
        @"text": self.title ?: @"",
        @"x": @(self.frame.origin.x),
        @"y": @(self.frame.origin.y),
        @"width": @(self.frame.size.width),
        @"height": @(self.frame.size.height),
    };
}

- (void)performClick:(id)sender {
    if (self.target != nil && self.action != NULL &&
        [self.target respondsToSelector:self.action]) {
        ((void (*)(id, SEL, id))objc_msgSend)(self.target, self.action, self);
    }
}
@end

@interface NSWindow : NSResponder
@property(nonatomic, copy) NSString* title;
@property(nonatomic, strong) NSView* contentView;
@property(nonatomic, assign) CGRect contentRect;
@property(nonatomic, assign) CGRect frame;
@property(nonatomic, assign) BOOL releasedWhenClosed;
@property(nonatomic, assign, getter=isVisible) BOOL visible;
@property(nonatomic, assign, getter=isKeyWindow) BOOL keyWindow;
@property(nonatomic, assign, getter=isMainWindow) BOOL mainWindow;
- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSWindowStyleMask)styleMask
                            backing:(NSBackingStoreType)backingStoreType
                              defer:(BOOL)deferred;
- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSWindowStyleMask)styleMask
                            backing:(NSBackingStoreType)backingStoreType
                              defer:(BOOL)deferred
                             screen:(id)screen;
- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSWindowStyleMask)styleMask
                            backing:(NSBackingStoreType)backingStoreType
                              defer:(BOOL)deferred
                             screen:(id)screen
                      platformWindow:(id)platformWindow;
- (void)center;
- (void)makeKeyAndOrderFront:(id)sender;
- (void)makeKeyWindow;
- (void)orderFrontRegardless;
- (void)orderFront:(id)sender;
- (void)orderBack:(id)sender;
- (void)setFrame:(CGRect)frame display:(BOOL)display;
- (void)setFrame:(CGRect)frame display:(BOOL)display animate:(BOOL)animate;
- (CGFloat)backingScaleFactor;
- (CGRect)contentRectForFrameRect:(CGRect)frameRect;
- (CGRect)frameRectForContentRect:(CGRect)contentRect;
- (CGRect)frameRectForContentRect:(CGRect)contentRect
                         styleMask:(NSWindowStyleMask)styleMask;
- (CGRect)convertRectToBacking:(CGRect)rect;
- (void)orderOut:(id)sender;
@end

@implementation NSWindow
- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSWindowStyleMask)styleMask
                            backing:(NSBackingStoreType)backingStoreType
                              defer:(BOOL)deferred {
    (void)styleMask;
    (void)backingStoreType;
    (void)deferred;
    self = [super init];
    if (self) {
        _contentRect = contentRect;
        _frame = contentRect;
        _contentView = [[NSView alloc] initWithFrame:contentRect];
        _contentView.nextResponder = self;
        MosaicEventView = _contentView;
        MosaicEventWindow = self;
        MosaicViews = [NSMutableArray array];
        MosaicWindowState = [@{
            @"visible": @NO,
            @"title": @"macOS guest",
            @"width": @(contentRect.size.width),
            @"height": @(contentRect.size.height),
        } mutableCopy];
    }
    return self;
}

- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSWindowStyleMask)styleMask
                            backing:(NSBackingStoreType)backingStoreType
                              defer:(BOOL)deferred
                             screen:(id)screen {
    (void)screen;
    return [self initWithContentRect:contentRect
                           styleMask:styleMask
                             backing:backingStoreType
                               defer:deferred];
}

- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSWindowStyleMask)styleMask
                            backing:(NSBackingStoreType)backingStoreType
                              defer:(BOOL)deferred
                             screen:(id)screen
                      platformWindow:(id)platformWindow {
    (void)screen;
    (void)platformWindow;
    return [self initWithContentRect:contentRect
                           styleMask:styleMask
                             backing:backingStoreType
                               defer:deferred];
}

- (void)setTitle:(NSString*)title {
    _title = [title copy];
    MosaicWindowState[@"title"] = _title ?: @"macOS guest";
    MosaicPublishUI();
}

- (void)setContentView:(NSView*)contentView {
    _contentView = contentView;
    _contentView.nextResponder = self;
    MosaicEventView = contentView;
    MosaicEventWindow = self;
    // GLFWContentView is initialized with `init` (like the real AppKit
    // subclass) and therefore starts with a zero frame.  NSWindow normally
    // resizes it to the current content area when it is attached; mirror that
    // behaviour so glfwGetFramebufferSizeCocoa observes the requested size.
    if (contentView != nil &&
        (contentView.frame.size.width <= 0 || contentView.frame.size.height <= 0)) {
        contentView.frame = CGRectMake(0, 0, _contentRect.size.width, _contentRect.size.height);
    }
    MosaicViews = [NSMutableArray array];
    if (contentView != nil) {
        [MosaicViews addObject:[contentView mosaicDescription]];
    }
    MosaicPublishUI();
}

- (void)setFrame:(CGRect)frame display:(BOOL)display {
    (void)display;
    _frame = frame;
    _contentRect = frame;
    self.contentView.frame = CGRectMake(0, 0, frame.size.width, frame.size.height);
    MosaicWindowState[@"width"] = @(frame.size.width);
    MosaicWindowState[@"height"] = @(frame.size.height);
    MosaicPublishUI();
}

- (CGFloat)backingScaleFactor {
    return 1.0;
}

- (CGRect)contentRectForFrameRect:(CGRect)frameRect {
    return frameRect;
}

- (CGRect)frameRectForContentRect:(CGRect)contentRect {
    return contentRect;
}

- (CGRect)frameRectForContentRect:(CGRect)contentRect
                         styleMask:(NSWindowStyleMask)styleMask {
    (void)styleMask;
    return contentRect;
}

- (CGRect)convertRectToBacking:(CGRect)rect {
    return rect;
}

- (void)center {}

- (void)makeKeyAndOrderFront:(id)sender {
    (void)sender;
    if (self.nextResponder == nil) {
        self.nextResponder = NSApp;
    }
    MosaicWindowState[@"visible"] = @YES;
    self.visible = YES;
    self.keyWindow = YES;
    self.mainWindow = YES;
    MosaicPublishUI();
}

- (void)makeKeyWindow {
    [self makeKeyAndOrderFront:nil];
}

- (void)orderFrontRegardless {
    [self makeKeyAndOrderFront:nil];
}

- (void)orderFront:(id)sender {
    [self makeKeyAndOrderFront:sender];
}

- (void)orderBack:(id)sender {
    (void)sender;
}

- (void)setFrame:(CGRect)frame display:(BOOL)display animate:(BOOL)animate {
    (void)animate;
    [self setFrame:frame display:display];
}

- (void)orderOut:(id)sender {
    (void)sender;
    MosaicWindowState[@"visible"] = @NO;
    self.visible = NO;
    self.keyWindow = NO;
    self.mainWindow = NO;
    MosaicPublishUI();
}
@end

// Chromium normally owns its top-level window through NSWindowController.
// Keeping a real controller object (instead of the generic nil-returning stub)
// lets the browser reach makeKeyAndOrderFront: and therefore the UIKit guest
// surface. The controller intentionally has no native window ownership: the
// NSWindow bridge above remains the source of truth for snapshots.
@interface NSWindowController : NSResponder
@property(nonatomic, strong) NSWindow* window;
- (instancetype)initWithWindow:(NSWindow*)window;
- (void)showWindow:(id)sender;
- (void)windowDidLoad;
@end

@implementation NSWindowController
- (instancetype)initWithWindow:(NSWindow*)window {
    self = [super init];
    if (self) {
        _window = window;
        if (_window != nil) {
            _window.nextResponder = self;
        }
        self.nextResponder = NSApp;
        [self windowDidLoad];
    }
    return self;
}

- (void)showWindow:(id)sender {
    (void)sender;
    [self.window makeKeyAndOrderFront:self];
}

- (void)windowDidLoad {}
@end

@interface NSEvent : MOSAICAppKitStub
@property(nonatomic, assign) NSEventType type;
@property(nonatomic, assign) CGPoint locationInWindow;
@property(nonatomic, assign) NSUInteger modifierFlags;
@property(nonatomic, assign) NSInteger buttonNumber;
@property(nonatomic, assign) NSTimeInterval timestamp;
@property(nonatomic, assign) NSInteger windowNumber;
@property(nonatomic, assign) short subtype;
@property(nonatomic, assign) NSInteger data1;
@property(nonatomic, assign) NSInteger data2;
@property(nonatomic, assign) double scrollingDeltaX;
@property(nonatomic, assign) double scrollingDeltaY;
@property(nonatomic, assign) double deltaX;
@property(nonatomic, assign) double deltaY;
@property(nonatomic, assign) NSUInteger keyCode;
@property(nonatomic, copy) NSString* characters;
@property(nonatomic, copy) NSString* charactersIgnoringModifiers;
@property(nonatomic, assign) BOOL isARepeat;
@property(nonatomic, strong) NSWindow* window;
+ (instancetype)otherEventWithType:(NSEventType)type
                           location:(CGPoint)location
                      modifierFlags:(NSUInteger)modifierFlags
                          timestamp:(NSTimeInterval)timestamp
                       windowNumber:(NSInteger)windowNumber
                            context:(id)context
                              subtype:(short)subtype
                              data1:(NSInteger)data1
                              data2:(NSInteger)data2;
+ (instancetype)mosaicEventWithType:(NSEventType)type
                            location:(CGPoint)location
                      modifierFlags:(NSUInteger)modifierFlags
                        buttonNumber:(NSInteger)buttonNumber
                     scrollingDeltaX:(double)scrollingDeltaX
                     scrollingDeltaY:(double)scrollingDeltaY
                            keyCode:(NSUInteger)keyCode
                         characters:(NSString*)characters
              charactersIgnoringModifiers:(NSString*)charactersIgnoringModifiers
                            isRepeat:(BOOL)isRepeat;
+ (CGPoint)mouseLocation;
+ (CGPoint)mouseLocationOutsideOfEventStream;
- (BOOL)hasPreciseScrollingDeltas;
- (BOOL)isDirectionInvertedFromDevice;
@end

@implementation NSEvent
@synthesize type = _type;
@synthesize locationInWindow = _locationInWindow;
@synthesize modifierFlags = _modifierFlags;
@synthesize buttonNumber = _buttonNumber;
@synthesize timestamp = _timestamp;
@synthesize windowNumber = _windowNumber;
@synthesize subtype = _subtype;
@synthesize data1 = _data1;
@synthesize data2 = _data2;
@synthesize scrollingDeltaX = _scrollingDeltaX;
@synthesize scrollingDeltaY = _scrollingDeltaY;
@synthesize deltaX = _deltaX;
@synthesize deltaY = _deltaY;
@synthesize keyCode = _keyCode;
@synthesize characters = _characters;
@synthesize charactersIgnoringModifiers = _charactersIgnoringModifiers;
@synthesize isARepeat = _isARepeat;
@synthesize window = _window;

+ (instancetype)mosaicEventWithType:(NSEventType)type
                            location:(CGPoint)location
                      modifierFlags:(NSUInteger)modifierFlags
                        buttonNumber:(NSInteger)buttonNumber
                     scrollingDeltaX:(double)scrollingDeltaX
                     scrollingDeltaY:(double)scrollingDeltaY
                            keyCode:(NSUInteger)keyCode
                         characters:(NSString*)characters
              charactersIgnoringModifiers:(NSString*)charactersIgnoringModifiers
                            isRepeat:(BOOL)isRepeat {
    NSEvent* event = [[self alloc] init];
    event.type = type;
    event.locationInWindow = location;
    event.modifierFlags = modifierFlags;
    event.buttonNumber = buttonNumber;
    event.timestamp = CFAbsoluteTimeGetCurrent();
    event.scrollingDeltaX = scrollingDeltaX;
    event.scrollingDeltaY = scrollingDeltaY;
    event.deltaX = scrollingDeltaX;
    event.deltaY = scrollingDeltaY;
    event.keyCode = keyCode;
    event.characters = characters ?: @"";
    event.charactersIgnoringModifiers = charactersIgnoringModifiers ?: event.characters;
    event.isARepeat = isRepeat;
    event.window = MosaicEventWindow;
    MosaicLastEventLocation = location;
    return event;
}

+ (instancetype)otherEventWithType:(NSEventType)type
                           location:(CGPoint)location
                      modifierFlags:(NSUInteger)modifierFlags
                          timestamp:(NSTimeInterval)timestamp
                       windowNumber:(NSInteger)windowNumber
                            context:(id)context
                            subtype:(short)subtype
                              data1:(NSInteger)data1
                              data2:(NSInteger)data2 {
    NSEvent* event = [self mosaicEventWithType:type
                                      location:location
                                modifierFlags:modifierFlags
                                  buttonNumber:0
                               scrollingDeltaX:0.0
                               scrollingDeltaY:0.0
                                      keyCode:0
                                   characters:nil
                        charactersIgnoringModifiers:nil
                                      isRepeat:NO];
    event.timestamp = timestamp;
    event.windowNumber = windowNumber;
    event.subtype = subtype;
    event.data1 = data1;
    event.data2 = data2;
    (void)context;
    return event;
}

+ (CGPoint)mouseLocation { return MosaicLastEventLocation; }
+ (CGPoint)mouseLocationOutsideOfEventStream { return MosaicLastEventLocation; }
- (BOOL)hasPreciseScrollingDeltas { return YES; }
- (BOOL)isDirectionInvertedFromDevice { return NO; }
@end

static void MosaicSendInputEventToView(NSDictionary* payload) {
    if (MosaicEventView == nil || ![payload isKindOfClass:NSDictionary.class]) {
        return;
    }
    NSString* kind = payload[@"kind"];
    CGFloat width = MAX(1.0, MosaicEventView.bounds.size.width);
    CGFloat height = MAX(1.0, MosaicEventView.bounds.size.height);
    CGFloat x = MIN(MAX([payload[@"x"] doubleValue], 0.0), width);
    CGFloat y = MIN(MAX([payload[@"y"] doubleValue], 0.0), height);
    // UIKit and ImGui use a top-left origin, while an AppKit event location is
    // measured from the bottom-left of the content view.
    CGPoint location = CGPointMake(x, height - y);
    NSUInteger modifiers = (NSUInteger)[payload[@"modifiers"] unsignedIntegerValue];
    NSInteger button = [payload[@"button"] integerValue];
    NSUInteger keyCode = [payload[@"keyCode"] unsignedIntegerValue];
    NSEventType eventType = NSEventTypeApplicationDefined;
    if ([kind isEqualToString:@"mouseDown"]) {
        eventType = button == 1 ? NSEventTypeRightMouseDown :
                   button == 2 ? NSEventTypeOtherMouseDown : NSEventTypeLeftMouseDown;
    } else if ([kind isEqualToString:@"mouseUp"]) {
        eventType = button == 1 ? NSEventTypeRightMouseUp :
                   button == 2 ? NSEventTypeOtherMouseUp : NSEventTypeLeftMouseUp;
    } else if ([kind isEqualToString:@"mouseMove"]) {
        eventType = [payload[@"buttons"] integerValue] != 0
            ? NSEventTypeLeftMouseDragged : NSEventTypeMouseMoved;
    } else if ([kind isEqualToString:@"scroll"]) {
        eventType = NSEventTypeScrollWheel;
    } else if ([kind isEqualToString:@"keyDown"]) {
        eventType = NSEventTypeKeyDown;
    } else if ([kind isEqualToString:@"keyUp"]) {
        eventType = NSEventTypeKeyUp;
    } else if ([kind isEqualToString:@"flagsChanged"]) {
        eventType = NSEventTypeFlagsChanged;
    }
    NSEvent* event = [NSEvent mosaicEventWithType:eventType
                                          location:location
                                    modifierFlags:modifiers
                                      buttonNumber:button
                                   scrollingDeltaX:[payload[@"deltaX"] doubleValue]
                                   scrollingDeltaY:[payload[@"deltaY"] doubleValue]
                                          keyCode:keyCode
                                       characters:payload[@"characters"]
                            charactersIgnoringModifiers:payload[@"charactersIgnoringModifiers"]
                                          isRepeat:[payload[@"repeat"] boolValue]];
    SEL selector = NULL;
    if ([kind isEqualToString:@"mouseDown"]) {
        selector = button == 1 ? @selector(rightMouseDown:) :
                   button == 2 ? @selector(otherMouseDown:) : @selector(mouseDown:);
    } else if ([kind isEqualToString:@"mouseUp"]) {
        selector = button == 1 ? @selector(rightMouseUp:) :
                   button == 2 ? @selector(otherMouseUp:) : @selector(mouseUp:);
    } else if ([kind isEqualToString:@"mouseMove"]) {
        selector = [payload[@"buttons"] integerValue] != 0
            ? @selector(mouseDragged:) : @selector(mouseMoved:);
    } else if ([kind isEqualToString:@"scroll"]) {
        selector = @selector(scrollWheel:);
    } else if ([kind isEqualToString:@"keyDown"]) {
        selector = @selector(keyDown:);
    } else if ([kind isEqualToString:@"keyUp"]) {
        selector = @selector(keyUp:);
    } else if ([kind isEqualToString:@"flagsChanged"]) {
        selector = @selector(flagsChanged:);
    }
    if (selector == NULL || ![MosaicEventView respondsToSelector:selector]) {
        return;
    }
    typedef void (*EventMessage)(id, SEL, id);
    ((EventMessage)objc_msgSend)(MosaicEventView, selector, event);
    if (!MosaicLoggedInput) {
        MosaicLoggedInput = YES;
        MosaicLogOpenGLState("input event stream attached to GLFWContentView");
    }
}

static void MosaicPollInputEvents(void) {
    NSString* path = MosaicInputPath();
    if (path.length == 0 || MosaicEventView == nil) {
        return;
    }
    if (MosaicInputRemainder == nil) {
        MosaicInputRemainder = [NSMutableData data];
    }

    // The input file is an append-only stream. Reading it from byte zero on
    // every swap made the cost grow with the number of touch/mouse events and
    // eventually starved MemDBG's event loop. Tail only the newly appended
    // bytes, and retain one incomplete JSON line across polls.
    int fd = open(path.fileSystemRepresentation, O_RDONLY);
    if (fd < 0) {
        return;
    }
    struct stat attributes;
    if (fstat(fd, &attributes) != 0 || attributes.st_size < 0) {
        close(fd);
        return;
    }
    const uint64_t fileSize = (uint64_t)attributes.st_size;
    if ((uint64_t)MosaicInputOffset > fileSize) {
        MosaicInputOffset = 0;
        [MosaicInputRemainder setLength:0];
    }
    if ((uint64_t)MosaicInputOffset < fileSize &&
        lseek(fd, (off_t)MosaicInputOffset, SEEK_SET) != (off_t)-1) {
        uint8_t chunk[16 * 1024];
        size_t budget = 256 * 1024; // Bound input work per guest iteration.
        while (budget > 0) {
            const size_t requested = MIN(sizeof(chunk), budget);
            const ssize_t count = read(fd, chunk, requested);
            if (count <= 0) break;
            [MosaicInputRemainder appendBytes:chunk length:(NSUInteger)count];
            MosaicInputOffset += (NSUInteger)count;
            budget -= (size_t)count;
        }
    }
    close(fd);

    const uint8_t* bytes = MosaicInputRemainder.bytes;
    NSUInteger consumed = 0;
    for (NSUInteger index = 0; index < MosaicInputRemainder.length; ++index) {
        if (bytes[index] != '\n') continue;
        NSData* line = [MosaicInputRemainder subdataWithRange:
            NSMakeRange(consumed, index - consumed)];
        NSDictionary* payload = [NSJSONSerialization JSONObjectWithData:line options:0 error:nil];
        if ([payload isKindOfClass:NSDictionary.class]) {
            MosaicSendInputEventToView(payload);
        }
        consumed = index + 1;
    }
    if (consumed > 0) {
        [MosaicInputRemainder replaceBytesInRange:NSMakeRange(0, consumed)
                                        withBytes:NULL length:0];
    }
    // A malformed producer must not turn this stream into an unbounded
    // allocation. Drop an oversized partial line and recover on the next
    // complete event.
    if (MosaicInputRemainder.length > 1024 * 1024) {
        [MosaicInputRemainder setLength:0];
    }
}

@interface NSApplication : NSResponder
{
    id _appearance;
    id _applicationIconImage;
    BOOL _active;
    BOOL _didFinishLaunching;
}
@property(nonatomic, strong) id<NSApplicationDelegate> delegate;
+ (instancetype)sharedApplication;
- (void)run;
- (void)finishLaunching;
- (void)stop:(id)sender;
- (void)postEvent:(NSEvent*)event atStart:(BOOL)atStart;
- (void)activateIgnoringOtherApps:(BOOL)flag;
- (BOOL)setActivationPolicy:(NSInteger)activationPolicy;
- (BOOL)isRunning;
- (BOOL)isActive;
- (void)setMenu:(NSMenu*)menu;
- (NSMenu*)menu;
- (void)setAppearance:(id)appearance;
- (id)effectiveAppearance;
- (void)setApplicationIconImage:(id)image;
- (id)applicationIconImage;
- (NSArray*)windows;
- (NSEvent*)currentEvent;
- (BOOL)isFullKeyboardAccessEnabled;
- (void)terminate:(id)sender;
@end

// Desktop classes referenced by Chromium outside the initial Mosaic window
// subset. Keep their Objective-C identity valid so class refs bind cleanly;
// feature-specific methods can be promoted from the fallback base as the
// corresponding iOS bridge is implemented.
#define MOSAIC_APPKIT_STUB(name) \
    @interface name : MOSAICAppKitStub @end \
    @implementation name @end

#define MOSAIC_APPKIT_VIEW_STUB(name) \
    @interface name : NSView @end \
    @implementation name @end

MOSAIC_APPKIT_STUB(NSAccessibilityCustomAction)
MOSAIC_APPKIT_STUB(NSAccessibilityElement)
MOSAIC_APPKIT_STUB(NSAccessibilityRemoteUIElement)
MOSAIC_APPKIT_STUB(NSAlert)
MOSAIC_APPKIT_STUB(NSAnimation)
MOSAIC_APPKIT_STUB(NSAnimationContext)
@interface NSAppearance : MOSAICAppKitStub {
    NSString* _name;
}
+ (instancetype)appearanceNamed:(NSAppearanceName)name;
+ (instancetype)currentAppearance;
+ (void)setCurrentAppearance:(NSAppearance*)appearance;
- (NSString*)name;
- (NSString*)bestMatchFromAppearancesWithNames:(NSArray<NSAppearanceName>*)names;
- (BOOL)allowsVibrancy;
@end

@implementation NSAppearance
+ (instancetype)appearanceNamed:(NSAppearanceName)name {
    NSAppearance* appearance = [[self alloc] init];
    appearance->_name = [name copy] ?: NSAppearanceNameAqua;
    return appearance;
}

+ (instancetype)currentAppearance {
    static NSAppearance* appearance;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        appearance = [self appearanceNamed:NSAppearanceNameAqua];
    });
    return appearance;
}

+ (void)setCurrentAppearance:(NSAppearance*)appearance {
    (void)appearance;
}

- (NSString*)name { return _name ?: NSAppearanceNameAqua; }

- (NSString*)bestMatchFromAppearancesWithNames:(NSArray<NSAppearanceName>*)names {
    if (names.count == 0) return nil;
    for (NSString* candidate in names) {
        if ([candidate isEqualToString:self.name]) return candidate;
    }
    return names.firstObject;
}

- (BOOL)allowsVibrancy { return NO; }
@end

MOSAIC_APPKIT_STUB(NSBezierPath)
MOSAIC_APPKIT_STUB(NSBitmapImageRep)
MOSAIC_APPKIT_STUB(NSCandidateListTouchBarItem)
// Qt's Cocoa theme queries these colors while the platform plugin is being
// constructed. Returning real color objects keeps that initialization path
// valid on iOS and gives later CGColor queries a stable value.
@interface NSColor : MOSAICAppKitStub {
    CGFloat _red;
    CGFloat _green;
    CGFloat _blue;
    CGFloat _alpha;
}
+ (instancetype)colorWithCalibratedRed:(CGFloat)red
                                  green:(CGFloat)green
                                   blue:(CGFloat)blue
                                  alpha:(CGFloat)alpha;
+ (instancetype)colorWithDeviceCyan:(CGFloat)cyan
                              magenta:(CGFloat)magenta
                               yellow:(CGFloat)yellow
                                black:(CGFloat)black
                                alpha:(CGFloat)alpha;
+ (instancetype)clearColor;
+ (instancetype)whiteColor;
+ (instancetype)blackColor;
+ (instancetype)redColor;
+ (instancetype)greenColor;
+ (instancetype)blueColor;
+ (instancetype)yellowColor;
+ (instancetype)orangeColor;
+ (instancetype)purpleColor;
+ (instancetype)brownColor;
+ (instancetype)cyanColor;
+ (instancetype)magentaColor;
+ (instancetype)grayColor;
+ (instancetype)lightGrayColor;
+ (instancetype)darkGrayColor;
+ (instancetype)controlTextColor;
+ (instancetype)disabledControlTextColor;
+ (instancetype)headerTextColor;
+ (instancetype)textColor;
+ (instancetype)labelColor;
+ (instancetype)secondaryLabelColor;
+ (instancetype)windowBackgroundColor;
+ (instancetype)controlColor;
+ (instancetype)controlBackgroundColor;
+ (instancetype)selectedControlColor;
+ (instancetype)selectedControlTextColor;
+ (instancetype)textBackgroundColor;
+ (instancetype)unemphasizedSelectedContentBackgroundColor;
+ (instancetype)linkColor;
+ (instancetype)placeholderTextColor;
+ (instancetype)controlAccentColor;
+ (instancetype)unemphasizedSelectedTextColor;
+ (instancetype)selectedMenuItemTextColor;
+ (NSArray*)alternatingContentBackgroundColors;
+ (instancetype)selectedContentBackgroundColor;
+ (instancetype)alternateSelectedControlTextColor;
+ (instancetype)keyboardFocusIndicatorColor;
+ (instancetype)gridColor;
+ (instancetype)separatorColor;
+ (instancetype)shadowColor;
- (CGFloat)redComponent;
- (CGFloat)greenComponent;
- (CGFloat)blueComponent;
- (CGFloat)alphaComponent;
- (NSInteger)colorSpaceModel;
- (id)colorSpace;
- (CGColorRef)CGColor;
- (instancetype)colorUsingType:(NSInteger)type;
- (instancetype)blendedColorWithFraction:(CGFloat)fraction ofColor:(NSColor*)color;
- (instancetype)highlightWithLevel:(CGFloat)level;
- (instancetype)shadowWithLevel:(CGFloat)level;
- (void)set;
- (void)setFill;
- (void)setStroke;
@end

@implementation NSColor
+ (instancetype)colorWithCalibratedRed:(CGFloat)red
                                  green:(CGFloat)green
                                   blue:(CGFloat)blue
                                  alpha:(CGFloat)alpha {
    NSColor* color = [[self alloc] init];
    color->_red = fmax(0.0, fmin(1.0, red));
    color->_green = fmax(0.0, fmin(1.0, green));
    color->_blue = fmax(0.0, fmin(1.0, blue));
    color->_alpha = fmax(0.0, fmin(1.0, alpha));
    return color;
}

+ (instancetype)colorWithDeviceCyan:(CGFloat)cyan
                              magenta:(CGFloat)magenta
                               yellow:(CGFloat)yellow
                                black:(CGFloat)black
                                alpha:(CGFloat)alpha {
    return [self colorWithCalibratedRed:(1.0 - fmin(1.0, cyan)) * (1.0 - fmin(1.0, black))
                                   green:(1.0 - fmin(1.0, magenta)) * (1.0 - fmin(1.0, black))
                                    blue:(1.0 - fmin(1.0, yellow)) * (1.0 - fmin(1.0, black))
                                   alpha:alpha];
}

+ (instancetype)clearColor { return [self colorWithCalibratedRed:0 green:0 blue:0 alpha:0]; }
+ (instancetype)whiteColor { return [self colorWithCalibratedRed:1 green:1 blue:1 alpha:1]; }
+ (instancetype)blackColor { return [self colorWithCalibratedRed:0 green:0 blue:0 alpha:1]; }
+ (instancetype)redColor { return [self colorWithCalibratedRed:1 green:0 blue:0 alpha:1]; }
+ (instancetype)greenColor { return [self colorWithCalibratedRed:0 green:1 blue:0 alpha:1]; }
+ (instancetype)blueColor { return [self colorWithCalibratedRed:0 green:0 blue:1 alpha:1]; }
+ (instancetype)yellowColor { return [self colorWithCalibratedRed:1 green:1 blue:0 alpha:1]; }
+ (instancetype)orangeColor { return [self colorWithCalibratedRed:1 green:0.5 blue:0 alpha:1]; }
+ (instancetype)purpleColor { return [self colorWithCalibratedRed:0.5 green:0 blue:0.5 alpha:1]; }
+ (instancetype)brownColor { return [self colorWithCalibratedRed:0.6 green:0.4 blue:0.2 alpha:1]; }
+ (instancetype)cyanColor { return [self colorWithCalibratedRed:0 green:1 blue:1 alpha:1]; }
+ (instancetype)magentaColor { return [self colorWithCalibratedRed:1 green:0 blue:1 alpha:1]; }
+ (instancetype)grayColor { return [self colorWithCalibratedRed:0.5 green:0.5 blue:0.5 alpha:1]; }
+ (instancetype)lightGrayColor { return [self colorWithCalibratedRed:0.75 green:0.75 blue:0.75 alpha:1]; }
+ (instancetype)darkGrayColor { return [self colorWithCalibratedRed:0.25 green:0.25 blue:0.25 alpha:1]; }
+ (instancetype)controlTextColor { return [self blackColor]; }
+ (instancetype)disabledControlTextColor { return [self colorWithCalibratedRed:0 green:0 blue:0 alpha:0.5]; }
+ (instancetype)headerTextColor { return [self blackColor]; }
+ (instancetype)textColor { return [self blackColor]; }
+ (instancetype)labelColor { return [self blackColor]; }
+ (instancetype)secondaryLabelColor { return [self colorWithCalibratedRed:0 green:0 blue:0 alpha:0.55]; }
+ (instancetype)windowBackgroundColor { return [self whiteColor]; }
+ (instancetype)controlColor { return [self colorWithCalibratedRed:0.93 green:0.93 blue:0.93 alpha:1]; }
+ (instancetype)controlBackgroundColor { return [self controlColor]; }
+ (instancetype)selectedControlColor { return [self colorWithCalibratedRed:0.25 green:0.5 blue:0.95 alpha:1]; }
+ (instancetype)selectedControlTextColor { return [self whiteColor]; }
+ (instancetype)textBackgroundColor { return [self whiteColor]; }
+ (instancetype)unemphasizedSelectedContentBackgroundColor {
    return [self colorWithCalibratedRed:0.82 green:0.86 blue:0.94 alpha:1];
}
+ (instancetype)linkColor { return [self colorWithCalibratedRed:0.06 green:0.32 blue:0.82 alpha:1]; }
+ (instancetype)placeholderTextColor {
    return [self colorWithCalibratedRed:0 green:0 blue:0 alpha:0.35];
}
+ (instancetype)controlAccentColor { return [self selectedControlColor]; }
+ (instancetype)unemphasizedSelectedTextColor { return [self blackColor]; }
+ (instancetype)selectedMenuItemTextColor { return [self whiteColor]; }
+ (NSArray*)alternatingContentBackgroundColors {
    return @[[self whiteColor],
             [self colorWithCalibratedRed:0.96 green:0.96 blue:0.96 alpha:1]];
}
+ (instancetype)selectedContentBackgroundColor { return [self selectedControlColor]; }
+ (instancetype)alternateSelectedControlTextColor { return [self whiteColor]; }
+ (instancetype)keyboardFocusIndicatorColor { return [self selectedControlColor]; }
+ (instancetype)gridColor { return [self colorWithCalibratedRed:0.8 green:0.8 blue:0.8 alpha:1]; }
+ (instancetype)separatorColor { return [self colorWithCalibratedRed:0.8 green:0.8 blue:0.8 alpha:1]; }
+ (instancetype)shadowColor { return [self colorWithCalibratedRed:0 green:0 blue:0 alpha:0.5]; }

- (CGFloat)redComponent { return _red; }
- (CGFloat)greenComponent { return _green; }
- (CGFloat)blueComponent { return _blue; }
- (CGFloat)alphaComponent { return _alpha; }
- (NSInteger)colorSpaceModel { return 1; }
- (id)colorSpace { return self; }
- (NSString*)colorSpaceName { return NSGenericRGBColorSpace; }
- (void)getRed:(CGFloat*)red green:(CGFloat*)green blue:(CGFloat*)blue alpha:(CGFloat*)alpha {
    if (red != NULL) *red = _red;
    if (green != NULL) *green = _green;
    if (blue != NULL) *blue = _blue;
    if (alpha != NULL) *alpha = _alpha;
}
- (void)getWhite:(CGFloat*)white alpha:(CGFloat*)alpha {
    if (white != NULL) *white = (_red + _green + _blue) / 3.0;
    if (alpha != NULL) *alpha = _alpha;
}
- (CGColorRef)CGColor {
    return CGColorCreateGenericRGB(_red, _green, _blue, _alpha);
}
- (instancetype)colorUsingType:(NSInteger)type {
    (void)type;
    return self;
}
- (instancetype)colorUsingColorSpaceName:(NSColorSpaceName)colorSpaceName {
    (void)colorSpaceName;
    return self;
}
- (instancetype)colorUsingColorSpace:(id)colorSpace {
    (void)colorSpace;
    return self;
}
- (instancetype)blendedColorWithFraction:(CGFloat)fraction ofColor:(NSColor*)color {
    if (color == nil) return self;
    CGFloat amount = fmax(0.0, fmin(1.0, fraction));
    return [[self class] colorWithCalibratedRed:_red + (color->_red - _red) * amount
                                           green:_green + (color->_green - _green) * amount
                                            blue:_blue + (color->_blue - _blue) * amount
                                           alpha:_alpha + (color->_alpha - _alpha) * amount];
}
- (instancetype)highlightWithLevel:(CGFloat)level {
    return [self blendedColorWithFraction:fmax(0.0, fmin(1.0, level)) ofColor:[NSColor whiteColor]];
}
- (instancetype)shadowWithLevel:(CGFloat)level {
    return [self blendedColorWithFraction:fmax(0.0, fmin(1.0, level)) ofColor:[NSColor blackColor]];
}
- (void)set {}
- (void)setFill {}
- (void)setStroke {}
@end
MOSAIC_APPKIT_STUB(NSColorSampler)
MOSAIC_APPKIT_STUB(NSColorSpace)
MOSAIC_APPKIT_VIEW_STUB(NSControl)
MOSAIC_APPKIT_STUB(NSCursor)
MOSAIC_APPKIT_STUB(NSCustomTouchBarItem)
MOSAIC_APPKIT_STUB(NSDraggingItem)
MOSAIC_APPKIT_STUB(NSFont)
MOSAIC_APPKIT_STUB(NSFontDescriptor)
MOSAIC_APPKIT_STUB(NSFontManager)
MOSAIC_APPKIT_VIEW_STUB(NSGlassEffectView)
MOSAIC_APPKIT_STUB(NSGraphicsContext)
MOSAIC_APPKIT_STUB(NSGroupTouchBarItem)

// Qt's macOS image category is linked into FreeCAD's QtGui dylib. These
// methods preserve its symbol-image path without requiring AppKit itself;
// the UI bridge does not render SF Symbols, but returning a valid NSImage
// keeps the optional decoration path non-fatal.
@interface NSImage : MOSAICAppKitStub
+ (instancetype)imageWithSystemSymbolName:(NSString*)name
                    accessibilityDescription:(NSString*)description;
+ (instancetype)imageWithSize:(CGSize)size
                       flipped:(BOOL)flipped
                drawingHandler:(id)handler;
- (instancetype)imageWithSymbolConfiguration:(id)configuration;
@end

@implementation NSImage
+ (instancetype)imageWithSystemSymbolName:(NSString*)name
                    accessibilityDescription:(NSString*)description {
    (void)name;
    (void)description;
    return [[self alloc] init];
}

+ (instancetype)imageWithSize:(CGSize)size
                       flipped:(BOOL)flipped
                drawingHandler:(id)handler {
    (void)size;
    (void)flipped;
    (void)handler;
    return [[self alloc] init];
}

- (instancetype)imageWithSymbolConfiguration:(id)configuration {
    (void)configuration;
    return self;
}
@end

@interface NSImageSymbolConfiguration : MOSAICAppKitStub
+ (instancetype)configurationWithPointSize:(CGFloat)pointSize
                                     weight:(CGFloat)weight
                                      scale:(NSInteger)scale;
+ (instancetype)configurationWithHierarchicalColor:(id)color;
+ (instancetype)configurationWithPaletteColors:(NSArray*)colors;
+ (instancetype)configurationWithTintColor:(id)color;
- (instancetype)configurationByApplyingConfiguration:(NSImageSymbolConfiguration*)configuration;
@end

@implementation NSImageSymbolConfiguration
+ (instancetype)configurationWithPointSize:(CGFloat)pointSize
                                     weight:(CGFloat)weight
                                      scale:(NSInteger)scale {
    (void)pointSize;
    (void)weight;
    (void)scale;
    return [[self alloc] init];
}

+ (instancetype)configurationWithHierarchicalColor:(id)color {
    (void)color;
    return [[self alloc] init];
}

+ (instancetype)configurationWithPaletteColors:(NSArray*)colors {
    (void)colors;
    return [[self alloc] init];
}

+ (instancetype)configurationWithTintColor:(id)color {
    (void)color;
    return [[self alloc] init];
}

- (instancetype)configurationByApplyingConfiguration:(NSImageSymbolConfiguration*)configuration {
    (void)configuration;
    return self;
}
@end

MOSAIC_APPKIT_VIEW_STUB(NSImageView)
MOSAIC_APPKIT_STUB(NSMenu)
MOSAIC_APPKIT_STUB(NSMenuItem)
MOSAIC_APPKIT_STUB(NSNextStepFrame)
MOSAIC_APPKIT_STUB(NSOpenPanel)
MOSAIC_APPKIT_STUB(NSPasteboard)
MOSAIC_APPKIT_STUB(NSPasteboardItem)
@interface NSPopUpButton : NSControl @end
@implementation NSPopUpButton @end
MOSAIC_APPKIT_STUB(NSPopUpButtonCell)
MOSAIC_APPKIT_STUB(NSPopover)
MOSAIC_APPKIT_STUB(NSPreviewRepresentingActivityItem)
MOSAIC_APPKIT_STUB(NSPageLayout)
MOSAIC_APPKIT_STUB(NSPrintInfo)
MOSAIC_APPKIT_STUB(NSPrintPanel)
MOSAIC_APPKIT_STUB(NSRunningApplication)
MOSAIC_APPKIT_STUB(NSSavePanel)

// Qt's Cocoa platform creates QScreen objects from NSScreen rather than from
// CoreGraphics alone. Returning a real, internally consistent screen keeps
// display enumeration useful on iOS while leaving rendering ownership with
// the host surface bridge.
@interface NSScreen : MOSAICAppKitStub
@property(nonatomic, readonly) CGRect frame;
@property(nonatomic, readonly) CGRect visibleFrame;
@property(nonatomic, readonly) CGFloat backingScaleFactor;
@property(nonatomic, readonly) NSInteger depth;
@property(nonatomic, readonly, copy) NSDictionary* deviceDescription;
@property(nonatomic, readonly, copy) NSString* localizedName;
@property(nonatomic, readonly, strong) id colorSpace;
+ (NSArray<NSScreen*>*)screens;
+ (NSScreen*)mainScreen;
@end

@implementation NSScreen {
    CGRect _frame;
    CGRect _visibleFrame;
    CGFloat _backingScaleFactor;
    NSInteger _depth;
    NSDictionary* _deviceDescription;
    NSString* _localizedName;
    id _colorSpace;
}

+ (NSArray<NSScreen*>*)screens {
    static NSArray<NSScreen*>* screens;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        screens = @[[[self alloc] init]];
    });
    return screens;
}

+ (NSScreen*)mainScreen {
    return [self screens].firstObject;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        // Keep UIKit out of this shim's compile-time surface: UIKit declares
        // several Foundation classes that AppKit guests also bind by name.
        // Resolve only the two screen properties needed by Qt at runtime.
        Class screenClass = NSClassFromString(@"UIScreen");
        id mainScreen = screenClass != Nil
            ? ((id (*)(id, SEL))objc_msgSend)(screenClass, sel_registerName("mainScreen"))
            : nil;
        CGRect bounds = mainScreen != nil
            ? ((CGRect (*)(id, SEL))objc_msgSend)(mainScreen, sel_registerName("bounds"))
            : CGRectZero;
        if (bounds.size.width <= 0 || bounds.size.height <= 0) {
            bounds = CGRectMake(0, 0, 1194, 834);
        }
        CGFloat scale = mainScreen != nil
            ? ((CGFloat (*)(id, SEL))objc_msgSend)(mainScreen, sel_registerName("nativeScale"))
            : 1.0;
        _frame = bounds;
        _visibleFrame = bounds;
        _backingScaleFactor = scale > 0 ? scale : 1.0;
        _depth = 32;
        _localizedName = @"Mosaic Display";
        _deviceDescription = @{
            @"NSScreenNumber": @((NSUInteger)1),
            @"NSDeviceColorSpaceName": @"NSDeviceRGBColorSpace",
        };
    }
    return self;
}
@end

MOSAIC_APPKIT_STUB(NSScroller)
MOSAIC_APPKIT_STUB(NSShadow)
MOSAIC_APPKIT_STUB(NSSharingService)
MOSAIC_APPKIT_STUB(NSSharingServicePicker)
MOSAIC_APPKIT_STUB(NSSpeechSynthesizer)
MOSAIC_APPKIT_STUB(NSSpellChecker)
MOSAIC_APPKIT_STUB(NSStatusBar)
MOSAIC_APPKIT_STUB(NSStatusBarButton)
MOSAIC_APPKIT_STUB(NSTextInputContext)
MOSAIC_APPKIT_STUB(NSThemeFrame)
MOSAIC_APPKIT_STUB(NSTitlebarAccessoryViewController)
MOSAIC_APPKIT_STUB(NSToolbar)
MOSAIC_APPKIT_STUB(NSTouchBar)
MOSAIC_APPKIT_STUB(NSTrackingArea)
@interface NSViewController : NSResponder @end
@implementation NSViewController @end
MOSAIC_APPKIT_VIEW_STUB(NSVisualEffectView)
MOSAIC_APPKIT_STUB(NSWorkspace)
MOSAIC_APPKIT_STUB(NSWorkspaceOpenConfiguration)

// Qt PrintSupport and text services reference these AppKit subclasses during
// platform setup. They are intentionally lightweight, but retain the class
// hierarchy and singleton contracts expected by desktop callers.
@interface NSPanel : NSWindow
@property(nonatomic, assign, getter=isFloatingPanel) BOOL floatingPanel;
@property(nonatomic, assign) BOOL becomesKeyOnlyIfNeeded;
@property(nonatomic, assign) BOOL worksWhenModal;
@end

@implementation NSPanel
- (void)orderFrontRegardless {
    [super orderFrontRegardless];
}
@end

@interface NSColorPanel : NSPanel
+ (instancetype)sharedColorPanel;
@end

@implementation NSColorPanel
+ (instancetype)sharedColorPanel {
    static NSColorPanel* panel;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        panel = [[self alloc] initWithContentRect:CGRectZero
                                        styleMask:0
                                          backing:0
                                            defer:NO];
    });
    return panel;
}
@end

@interface NSFontPanel : NSPanel
+ (instancetype)sharedFontPanel;
@end

@implementation NSFontPanel
+ (instancetype)sharedFontPanel {
    static NSFontPanel* panel;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        panel = [[self alloc] initWithContentRect:CGRectZero
                                        styleMask:0
                                          backing:0
                                            defer:NO];
    });
    return panel;
}
@end

@interface NSTextView : NSView
@property(nonatomic, copy) NSString* string;
@property(nonatomic, assign, getter=isEditable) BOOL editable;
@property(nonatomic, assign, getter=isSelectable) BOOL selectable;
- (void)setString:(NSString*)string;
@end

@implementation NSTextView
- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        _editable = YES;
        _selectable = YES;
        _string = @"";
    }
    return self;
}

- (void)setString:(NSString*)string {
    _string = [string copy] ?: @"";
}

- (void)insertText:(id)string replacementRange:(NSRange)replacementRange {
    (void)replacementRange;
    if (!self.editable || string == nil) {
        return;
    }
    NSString* inserted = [string isKindOfClass:[NSString class]] ? string : [string description];
    self.string = [self.string stringByAppendingString:inserted ?: @""];
}
@end

// GLFW crea il contesto OpenGL con [[NSOpenGLPixelFormat alloc]
// initWithAttributes:] e [[NSOpenGLContext alloc] initWithFormat:
// shareContext:]; il forwarding generico ritornerebbe zero (nil) e GLFW
// fallirebbe glfwCreateWindow. Implementazioni minime che ritornano self.
typedef unsigned int MOSAIC_GLuint;
@interface NSOpenGLPixelFormat : MOSAICAppKitStub
- (instancetype)initWithAttributes:(const MOSAIC_GLuint*)attributes;
@end
@implementation NSOpenGLPixelFormat
- (instancetype)initWithAttributes:(const MOSAIC_GLuint*)attributes {
    (void)attributes;
    return [super init];
}
@end

@interface NSOpenGLContext : MOSAICAppKitStub
- (instancetype)initWithFormat:(NSOpenGLPixelFormat*)format shareContext:(id)share;
- (void)setView:(id)view;
- (void)makeCurrentContext;
- (void)update;
- (void)flushBuffer;
- (void)setValues:(const MOSAIC_GLuint*)values forParameter:(NSInteger)parameter;
@end
@implementation NSOpenGLContext
- (instancetype)initWithFormat:(NSOpenGLPixelFormat*)format shareContext:(id)share {
    (void)format;
    (void)share;
    return [super init];
}
- (void)setView:(id)view {
    (void)view;
}
- (void)makeCurrentContext {
    MosaicOpenGLContextMakeCurrent((__bridge void*)self);
}
- (void)update {
    MosaicOpenGLContextUpdate((__bridge void*)self);
}
- (void)flushBuffer {
    MosaicOpenGLContextFlush((__bridge void*)self);
}
- (void)setValues:(const MOSAIC_GLuint*)values forParameter:(NSInteger)parameter {
    MosaicOpenGLContextSetValues((__bridge void*)self, (const MosaicGLint*)values, parameter);
}
@end

@implementation NSApplication
+ (instancetype)sharedApplication {
    MosaicTraceAppKit("sharedApplication", self, _cmd);
    static NSApplication* application;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        application = [[self alloc] init];
        NSApp = application;
    });
    return application;
}

- (void)run {
    MosaicApplicationRunning = YES;
    [self finishLaunching];
    // AppKit's run method does not return until the application is stopped.
    // Returning immediately made Chromium's launcher exit before its browser
    // window and renderer could initialize. Pump the current thread's run loop
    // so timers, dispatch-main callbacks and Cocoa notifications continue to
    // work while the guest is attached to the runner.
    while (MosaicApplicationRunning) {
        @autoreleasepool {
            MosaicPollInputEvents();
            [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
                                     beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
        }
    }
}

- (void)finishLaunching {
    if (_didFinishLaunching) return;
    _didFinishLaunching = YES;
    _active = YES;
    if ([self.delegate respondsToSelector:@selector(applicationDidFinishLaunching:)]) {
        [self.delegate applicationDidFinishLaunching:nil];
    }
}

- (void)stop:(id)sender { (void)sender; MosaicApplicationRunning = NO; _active = NO; }
- (void)postEvent:(NSEvent*)event atStart:(BOOL)atStart {
    (void)atStart;
    [self sendEvent:event];
}
- (void)sendEvent:(NSEvent*)event {
    if (event == nil || MosaicEventView == nil) {
        return;
    }
    SEL selector = NULL;
    switch (event.type) {
        case NSEventTypeLeftMouseDown: selector = @selector(mouseDown:); break;
        case NSEventTypeLeftMouseUp: selector = @selector(mouseUp:); break;
        case NSEventTypeRightMouseDown: selector = @selector(rightMouseDown:); break;
        case NSEventTypeRightMouseUp: selector = @selector(rightMouseUp:); break;
        case NSEventTypeMouseMoved: selector = @selector(mouseMoved:); break;
        case NSEventTypeLeftMouseDragged: selector = @selector(mouseDragged:); break;
        case NSEventTypeRightMouseDragged: selector = @selector(rightMouseDragged:); break;
        case NSEventTypeOtherMouseDown: selector = @selector(otherMouseDown:); break;
        case NSEventTypeOtherMouseUp: selector = @selector(otherMouseUp:); break;
        case NSEventTypeOtherMouseDragged: selector = @selector(otherMouseDragged:); break;
        case NSEventTypeScrollWheel: selector = @selector(scrollWheel:); break;
        case NSEventTypeKeyDown: selector = @selector(keyDown:); break;
        case NSEventTypeKeyUp: selector = @selector(keyUp:); break;
        case NSEventTypeFlagsChanged: selector = @selector(flagsChanged:); break;
        default: break;
    }
    if (selector != NULL && [MosaicEventView respondsToSelector:selector]) {
        typedef void (*EventMessage)(id, SEL, id);
        ((EventMessage)objc_msgSend)(MosaicEventView, selector, event);
    }
}
- (NSEvent*)nextEventMatchingMask:(NSUInteger)mask
                         untilDate:(NSDate*)expiration
                            inMode:(NSString*)mode
                           dequeue:(BOOL)dequeue {
    (void)mask;
    (void)expiration;
    (void)mode;
    (void)dequeue;
    return nil;
}
- (void)activateIgnoringOtherApps:(BOOL)flag { _active = flag; }
- (BOOL)setActivationPolicy:(NSInteger)activationPolicy {
    (void)activationPolicy;
    return YES;
}
- (BOOL)isRunning { return MosaicApplicationRunning; }
- (BOOL)isActive { return _active; }
- (void)setMenu:(NSMenu*)menu {
    objc_setAssociatedObject(self, &MosaicApplicationMenuKey, menu,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
- (NSMenu*)menu {
    return objc_getAssociatedObject(self, &MosaicApplicationMenuKey);
}
- (void)setAppearance:(id)appearance { _appearance = appearance; }
- (id)effectiveAppearance { return _appearance ?: [NSAppearance currentAppearance]; }
- (void)setApplicationIconImage:(id)image { _applicationIconImage = image; }
- (id)applicationIconImage { return _applicationIconImage; }
- (NSArray*)windows {
    return MosaicEventWindow != nil ? @[MosaicEventWindow] : @[];
}
- (NSEvent*)currentEvent { return nil; }
- (BOOL)isFullKeyboardAccessEnabled { return NO; }
- (void)terminate:(id)sender { [self stop:sender]; }
@end
