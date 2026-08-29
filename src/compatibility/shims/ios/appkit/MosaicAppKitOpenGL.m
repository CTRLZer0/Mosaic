/*
 * Mosaic — AppKit OpenGL compatibility surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: EAGL-backed OpenGL context, framebuffer readback, and frame publication.
 * Changelog:
 * - 2026-08-29 — publish framebuffer images through the active runner-slot container.
 * - 2026-08-28 — extract the OpenGL surface from the AppKit core facade.
 */

#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <OpenGLES/EAGL.h>
#import <ImageIO/ImageIO.h>
#import <QuartzCore/CAMetalLayer.h>
#import <objc/message.h>
#import "MosaicAppKitCompatPrivate.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// GLFW exposes an NSOpenGLContext to the guest, while iOS only offers EAGL.
// Keep a small off-screen OpenGL ES target behind that object. The
// compatibility framework exports the state hooks below; MosaicMacOSCompat's
// gl* entry points forward into the same target and flushBuffer publishes an
// atomic PNG in the active runner-slot app-group container for the host UI.
typedef unsigned int MosaicGLenum;
typedef unsigned int MosaicGLuint;
typedef int MosaicGLint;
typedef int MosaicGLsizei;
typedef unsigned int MosaicGLbitfield;
typedef void MosaicGLvoid;

@class NSOpenGLContext;

static EAGLContext* MosaicEAGLContext;
static MosaicGLuint MosaicFramebuffer;
static MosaicGLuint MosaicColorTexture;
static int MosaicFramebufferWidth = 1400;
static int MosaicFramebufferHeight = 900;
static BOOL MosaicFramebufferReady = NO;
static CFAbsoluteTime MosaicLastFrameTime = 0;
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
static NSOpenGLContext* MosaicCurrentOpenGLContext;

static void MosaicLogOpenGLState(const char* message) {
    fprintf(stderr, "[MosaicOpenGL] %s\n", message);
    fflush(stderr);
}

static void MosaicEncodeAndPublishFrame(const uint8_t* pixels, size_t byteCount,
                                        size_t rowBytes) {
    if (pixels == NULL || byteCount == 0) {
        return;
    }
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
    MosaicFramebufferReady = status == 0x8CD5;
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
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* safe = [NSMutableString string];
    for (NSUInteger index = 0; index < key.length; ++index) {
        unichar character = [key characterAtIndex:index];
        if ([allowed characterIsMember:character]) {
            [safe appendFormat:@"%C", character];
        }
    }
    NSURL* groupURL = MosaicRunnerContainerURL();
    if (groupURL == nil) {
        if (!MosaicLoggedFramePublish) {
            MosaicLoggedFramePublish = YES;
            MosaicLogOpenGLState("runner app-group unavailable; using extension temporary directory");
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

static void MosaicPublishFramebuffer(void) {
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
    uint64_t pixelHash = 1469598103934665603ULL;
    for (size_t index = 0; index < byteCount; index += 16) {
        pixelHash ^= MosaicReadbackPixels[index];
        pixelHash *= 1099511628211ULL;
    }
    if (MosaicLastPixelHashValid && pixelHash == MosaicLastPixelHash) {
        return;
    }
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

typedef unsigned int MOSAIC_GLuint;
@interface NSOpenGLPixelFormat : MOSAICAppKitStub
- (instancetype)initWithAttributes:(const MOSAIC_GLuint*)attributes;
- (NSInteger)numberOfVirtualScreens;
- (void)getValues:(MosaicGLint*)values
     forAttribute:(MOSAIC_GLuint)attribute
 forVirtualScreen:(NSInteger)screen;
@end
@implementation NSOpenGLPixelFormat
- (instancetype)initWithAttributes:(const MOSAIC_GLuint*)attributes {
    (void)attributes;
    return [super init];
}
- (NSInteger)numberOfVirtualScreens {
    return 1;
}
- (void)getValues:(MosaicGLint*)values
     forAttribute:(MOSAIC_GLuint)attribute
 forVirtualScreen:(NSInteger)screen {
    (void)screen;
    if (values == NULL) return;
    // Match the capabilities exposed by the EAGL-backed target. These values
    // are consumed by Qt's QCocoa surface-format negotiation before it
    // adopts the compatibility context.
    switch (attribute) {
        case 5:  // NSOpenGLPFADoubleBuffer
        case 73: // NSOpenGLPFAAccelerated
            *values = 1;
            break;
        case 8:  // NSOpenGLPFAColorSize
            *values = 32;
            break;
        case 11: // NSOpenGLPFAAlphaSize
            *values = 8;
            break;
        case 12: // NSOpenGLPFADepthSize
            *values = 24;
            break;
        case 13: // NSOpenGLPFAStencilSize
            *values = 8;
            break;
        default:
            *values = 0;
            break;
    }
}
@end

@interface NSOpenGLContext : MOSAICAppKitStub
{
    NSOpenGLPixelFormat* _pixelFormat;
}
+ (instancetype)currentContext;
+ (void)clearCurrentContext;
- (instancetype)initWithFormat:(NSOpenGLPixelFormat*)format shareContext:(id)share;
- (NSOpenGLPixelFormat*)pixelFormat;
- (void)setView:(id)view;
- (void)makeCurrentContext;
- (void)update;
- (void)flushBuffer;
- (void)getValues:(MosaicGLint*)values forParameter:(NSInteger)parameter;
- (void)setValues:(const MOSAIC_GLuint*)values forParameter:(NSInteger)parameter;
@end
@implementation NSOpenGLContext
+ (instancetype)currentContext {
    return MosaicCurrentOpenGLContext;
}
+ (void)clearCurrentContext {
    MosaicCurrentOpenGLContext = nil;
}
- (instancetype)initWithFormat:(NSOpenGLPixelFormat*)format shareContext:(id)share {
    (void)share;
    self = [super init];
    if (self != nil) {
        _pixelFormat = format ?: [[NSOpenGLPixelFormat alloc] initWithAttributes:NULL];
    }
    return self;
}
- (NSOpenGLPixelFormat*)pixelFormat {
    return _pixelFormat;
}
- (void)setView:(id)view {
    (void)view;
}
- (void)makeCurrentContext {
    MosaicCurrentOpenGLContext = self;
    MosaicOpenGLContextMakeCurrent((__bridge void*)self);
}
- (void)update {
    MosaicOpenGLContextUpdate((__bridge void*)self);
}
- (void)flushBuffer {
    MosaicOpenGLContextFlush((__bridge void*)self);
}
- (void)getValues:(MosaicGLint*)values forParameter:(NSInteger)parameter {
    if (values == NULL) return;
    // NSOpenGLCPSwapInterval is 222; report a synchronized swap interval so
    // Qt does not busy-loop while the EAGL surface is being published.
    *values = parameter == 222 ? 1 : 0;
}
- (void)setValues:(const MOSAIC_GLuint*)values forParameter:(NSInteger)parameter {
    MosaicOpenGLContextSetValues((__bridge void*)self, (const MosaicGLint*)values, parameter);
}
@end
