/*
 * Mosaic — AppKit OpenGL compatibility backend
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: per-NSOpenGLContext backend selection, coherent ANGLE/EAGL context
 * ownership, realized framebuffer capabilities, readback and frame publication.
 * Changelog:
 * - 2026-08-30 — select ANGLE or native OpenGLES as complete context providers.
 * - 2026-08-30 — route GL entry points through the active backend and preserve share groups.
 * - 2026-08-30 — release backend-owned GPU objects when NSOpenGL contexts die.
 * - 2026-08-30 — make the per-context backend valid Objective-C and release owned readback storage.
 * - 2026-08-30 — replace process-global GL state with per-context EAGL/share-group backends.
 * - 2026-08-30 — back advertised depth24/stencil8 capabilities with a real packed attachment.
 * - 2026-08-30 — resize context framebuffers from the bound Cocoa view instead of one global size.
 * - 2026-08-29 — publish framebuffer images through the active runner-slot container.
 * - 2026-08-28 — extract the OpenGL surface from the AppKit core facade.
 */

#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <OpenGLES/EAGL.h>
#import <ImageIO/ImageIO.h>
#import <objc/runtime.h>
#import "MosaicAppKitCompatPrivate.h"

#include <mosaic/graphics/GraphicsBackendC.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef unsigned int MosaicGLenum;
typedef unsigned int MosaicGLuint;
typedef int MosaicGLint;
typedef int MosaicGLsizei;
typedef void MosaicGLvoid;

static const MosaicGLenum kMosaicGLFramebuffer = 0x8D40;
static const MosaicGLenum kMosaicGLRenderbuffer = 0x8D41;
static const MosaicGLenum kMosaicGLColorAttachment0 = 0x8CE0;
static const MosaicGLenum kMosaicGLDepthAttachment = 0x8D00;
static const MosaicGLenum kMosaicGLStencilAttachment = 0x8D20;
static const MosaicGLenum kMosaicGLFramebufferComplete = 0x8CD5;
static const MosaicGLenum kMosaicGLTexture2D = 0x0DE1;
static const MosaicGLenum kMosaicGLRGBA = 0x1908;
static const MosaicGLenum kMosaicGLUnsignedByte = 0x1401;
static const MosaicGLenum kMosaicGLDepth24Stencil8 = 0x88F0;

static const int kMosaicDefaultFramebufferWidth = 1400;
static const int kMosaicDefaultFramebufferHeight = 900;
static const int kMosaicMaximumFramebufferExtent = 8192;
static const CFTimeInterval kMosaicFrameInterval = 1.0 / 12.0;
static NSString* const kMosaicCurrentBackendThreadKey =
    @"dev.mosaic.appkit.currentOpenGLBackend";

static char kMosaicOpenGLBackendKey;
static char kMosaicOpenGLShareContextKey;

static volatile int32_t MosaicFrameEncodeBusy = 0;
static uint8_t* MosaicEncodePixels;
static size_t MosaicEncodeCapacity;
static BOOL MosaicLoggedFramePublish = NO;
static BOOL MosaicLoggedThermalThrottle = NO;

static void MosaicLogOpenGLState(const char* message) {
    fprintf(stderr, "[MosaicOpenGL] %s\n", message);
    fflush(stderr);
}

static void MosaicReleaseFrameProvider(void* info, const void* data, size_t size) {
    (void)info;
    (void)size;
    free((void*)data);
}

#include "MosaicAppKitANGLEBackend.inc"

@class MOSAICOpenGLBackendState;
static void MosaicDeleteFramebufferObjects(MOSAICOpenGLBackendState* backend);

@interface MOSAICOpenGLBackendState : NSObject {
@public
    uint8_t* readbackPixels;
    size_t readbackCapacity;
    uint64_t lastPixelHash;
    BOOL lastPixelHashValid;
}
@property(nonatomic, assign) uint32_t backendID;
@property(nonatomic, strong) EAGLContext* eaglContext;
@property(nonatomic, strong) MOSAICANGLEContextState* angleContext;
@property(nonatomic, assign) MosaicGLuint framebuffer;
@property(nonatomic, assign) MosaicGLuint colorTexture;
@property(nonatomic, assign) MosaicGLuint depthStencilRenderbuffer;
@property(nonatomic, assign) int width;
@property(nonatomic, assign) int height;
@property(nonatomic, assign) BOOL framebufferReady;
@property(nonatomic, assign) BOOL hasDepthStencil;
@property(nonatomic, assign) CFAbsoluteTime lastFrameTime;
@property(nonatomic, assign) BOOL loggedContextState;
@property(nonatomic, assign) BOOL loggedFrameSkip;
@property(nonatomic, assign) BOOL loggedFlush;
@end

@implementation MOSAICOpenGLBackendState
- (instancetype)init {
    self = [super init];
    if (self != nil) {
        _backendID = MOSAICGraphicsBackendNativeOpenGLES;
        _width = kMosaicDefaultFramebufferWidth;
        _height = kMosaicDefaultFramebufferHeight;
    }
    return self;
}

- (void)dealloc {
    MosaicDeleteFramebufferObjects(self);
    _angleContext = nil;
    _eaglContext = nil;
    free(readbackPixels);
    readbackPixels = NULL;
    readbackCapacity = 0;
}
@end

static MOSAICOpenGLBackendState* MosaicCurrentBackend(void) {
    id value = NSThread.currentThread.threadDictionary[kMosaicCurrentBackendThreadKey];
    return [value isKindOfClass:MOSAICOpenGLBackendState.class]
        ? (MOSAICOpenGLBackendState*)value : nil;
}

static void* MosaicResolveOpenGLSymbolForBackend(MOSAICOpenGLBackendState* backend,
                                                  const char* name) {
    if (name == NULL) return NULL;
    if (backend != nil && backend.backendID == MOSAICGraphicsBackendANGLE) {
        return MosaicANGLEOpenGLResolve(name);
    }
    return MOSAICGraphicsResolveBackendSymbol(MOSAICGraphicsBackendNativeOpenGLES, name);
}

__attribute__((visibility("default")))
void* MosaicOpenGLESResolve(const char* name) {
    return MOSAICGraphicsResolveCurrentSymbol(MOSAICGraphicsAPIOpenGL, name);
}

static uint32_t MosaicPreferredOpenGLBackend(void) {
    const char* value = getenv("MOSAIC_GRAPHICS_BACKEND");
    if (value == NULL || value[0] == '\0' || strcmp(value, "auto") == 0 ||
        strcmp(value, "automatic") == 0) {
        return MOSAIC_GRAPHICS_BACKEND_AUTOMATIC;
    }
    if (strcmp(value, "angle") == 0 || strcmp(value, "angle-metal") == 0) {
        return MOSAICGraphicsBackendANGLE;
    }
    if (strcmp(value, "opengles") == 0 || strcmp(value, "gles") == 0 ||
        strcmp(value, "eagl") == 0) {
        return MOSAICGraphicsBackendNativeOpenGLES;
    }
    fprintf(stderr,
            "[MosaicOpenGL] unsupported MOSAIC_GRAPHICS_BACKEND=%s for OpenGL; using automatic selection\n",
            value);
    fflush(stderr);
    return MOSAIC_GRAPHICS_BACKEND_AUTOMATIC;
}

static BOOL MosaicSelectOpenGLBackend(MOSAICOpenGLBackendState* sharedBackend,
                                      uint32_t* selectedBackend) {
    if (selectedBackend == NULL) return NO;
    if (sharedBackend != nil) {
        *selectedBackend = sharedBackend.backendID;
        return YES;
    }

    MOSAICGraphicsBackendRequirements requirements = {0};
    requirements.guestAPI = MOSAICGraphicsAPIOpenGL;
    requirements.presentation = 1;
    requirements.offscreen = 1;
    requirements.sharedContexts = 1;
    requirements.allowTranslation = 1;
    requirements.allowSoftware = 0;
    requirements.allowHeadless = 0;
    return MOSAICGraphicsSelectBackend(&requirements,
                                       MosaicPreferredOpenGLBackend(),
                                       selectedBackend) != 0;
}

static EAGLRenderingAPI MosaicRenderingAPIForSharedBackend(MOSAICOpenGLBackendState* shared) {
    if (shared.eaglContext != nil) return shared.eaglContext.API;
    return kEAGLRenderingAPIOpenGLES3;
}

static BOOL MosaicInitializeEAGLBackend(MOSAICOpenGLBackendState* backend,
                                       MOSAICOpenGLBackendState* sharedBackend) {
    if (backend == nil) return NO;
    EAGLRenderingAPI api = MosaicRenderingAPIForSharedBackend(sharedBackend);
    if (sharedBackend.eaglContext != nil) {
        backend.eaglContext = [[EAGLContext alloc]
            initWithAPI:api sharegroup:sharedBackend.eaglContext.sharegroup];
    } else {
        backend.eaglContext = [[EAGLContext alloc] initWithAPI:api];
        if (backend.eaglContext == nil && api != kEAGLRenderingAPIOpenGLES2) {
            api = kEAGLRenderingAPIOpenGLES2;
            backend.eaglContext = [[EAGLContext alloc] initWithAPI:api];
        }
    }
    if (backend.eaglContext == nil) return NO;
    if (sharedBackend.eaglContext != nil &&
        backend.eaglContext.sharegroup != sharedBackend.eaglContext.sharegroup) {
        MosaicLogOpenGLState("EAGL sharegroup mismatch");
        backend.eaglContext = nil;
        return NO;
    }
    backend.backendID = MOSAICGraphicsBackendNativeOpenGLES;
    return YES;
}

static BOOL MosaicInitializeANGLEBackend(MOSAICOpenGLBackendState* backend,
                                        MOSAICOpenGLBackendState* sharedBackend) {
    if (backend == nil) return NO;
    MOSAICANGLEContextState* shared = sharedBackend != nil ? sharedBackend.angleContext : nil;
    MOSAICANGLEContextState* angle = MosaicANGLECreateContext(
        shared, backend.width, backend.height);
    if (angle == nil) return NO;
    backend.backendID = MOSAICGraphicsBackendANGLE;
    backend.angleContext = angle;
    backend.framebuffer = 0;
    backend.framebufferReady = YES;
    backend.hasDepthStencil = angle.hasDepthStencil;
    return YES;
}

static MOSAICOpenGLBackendState* MosaicBackendForContext(id context, BOOL create) {
    if (context == nil) return nil;
    MOSAICOpenGLBackendState* backend =
        objc_getAssociatedObject(context, &kMosaicOpenGLBackendKey);
    if (backend != nil || !create) return backend;

    @synchronized (context) {
        backend = objc_getAssociatedObject(context, &kMosaicOpenGLBackendKey);
        if (backend != nil) return backend;

        id shareContext = objc_getAssociatedObject(context, &kMosaicOpenGLShareContextKey);
        MOSAICOpenGLBackendState* sharedBackend =
            shareContext != nil ? MosaicBackendForContext(shareContext, YES) : nil;
        backend = [[MOSAICOpenGLBackendState alloc] init];

        uint32_t selectedBackend = MOSAICGraphicsBackendNativeOpenGLES;
        if (!MosaicSelectOpenGLBackend(sharedBackend, &selectedBackend)) {
            MosaicLogOpenGLState("no graphics backend satisfies desktop OpenGL requirements");
            return nil;
        }

        BOOL initialized = NO;
        if (selectedBackend == MOSAICGraphicsBackendANGLE) {
            initialized = MosaicInitializeANGLEBackend(backend, sharedBackend);
            if (!initialized && sharedBackend == nil &&
                MOSAICGraphicsBackendIsAvailable(MOSAICGraphicsBackendNativeOpenGLES)) {
                MosaicLogOpenGLState("ANGLE initialization failed; falling back to native OpenGLES");
                initialized = MosaicInitializeEAGLBackend(backend, nil);
            }
        } else if (selectedBackend == MOSAICGraphicsBackendNativeOpenGLES) {
            initialized = MosaicInitializeEAGLBackend(backend, sharedBackend);
        }

        if (!initialized) {
            char message[192];
            snprintf(message, sizeof(message), "unable to initialize selected OpenGL backend %s",
                     MOSAICGraphicsBackendGetName(selectedBackend));
            MosaicLogOpenGLState(message);
            return nil;
        }

        objc_setAssociatedObject(context, &kMosaicOpenGLBackendKey, backend,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        id hostObject = backend.backendID == MOSAICGraphicsBackendANGLE
            ? (id)backend.angleContext : (id)backend.eaglContext;
        MosaicSemanticBindHostObject(context, hostObject);

        char message[192];
        snprintf(message, sizeof(message), "selected backend=%s context=%p shared=%s",
                 MOSAICGraphicsBackendGetName(backend.backendID),
                 (__bridge void*)context,
                 sharedBackend != nil ? "yes" : "no");
        MosaicLogOpenGLState(message);
    }
    return backend;
}

static BOOL MosaicMakeBackendCurrent(MOSAICOpenGLBackendState* backend) {
    if (backend == nil) return NO;
    BOOL current = backend.backendID == MOSAICGraphicsBackendANGLE
        ? MosaicANGLEMakeCurrent(backend.angleContext)
        : (backend.eaglContext != nil && [EAGLContext setCurrentContext:backend.eaglContext]);
    if (!current) return NO;
    if (!MOSAICGraphicsSetCurrentBackendForAPI(MOSAICGraphicsAPIOpenGL, backend.backendID)) {
        if (backend.backendID == MOSAICGraphicsBackendANGLE) MosaicANGLEClearCurrent();
        else [EAGLContext setCurrentContext:nil];
        return NO;
    }
    return YES;
}

static void MosaicDeleteFramebufferObjects(MOSAICOpenGLBackendState* backend) {
    if (backend == nil) return;
    if (backend.backendID == MOSAICGraphicsBackendANGLE) {
        backend.framebuffer = 0;
        backend.colorTexture = 0;
        backend.depthStencilRenderbuffer = 0;
        backend.framebufferReady = backend.angleContext != nil && backend.angleContext.surface != NULL;
        backend.hasDepthStencil = backend.angleContext != nil && backend.angleContext.hasDepthStencil;
        return;
    }
    if (backend.eaglContext == nil) return;

    EAGLContext* previous = [EAGLContext currentContext];
    [EAGLContext setCurrentContext:backend.eaglContext];
    typedef void (*DeleteProc)(MosaicGLsizei, const MosaicGLuint*);
    DeleteProc deleteFramebuffers = (DeleteProc)MosaicResolveOpenGLSymbolForBackend(
        backend, "glDeleteFramebuffers");
    DeleteProc deleteTextures = (DeleteProc)MosaicResolveOpenGLSymbolForBackend(
        backend, "glDeleteTextures");
    DeleteProc deleteRenderbuffers = (DeleteProc)MosaicResolveOpenGLSymbolForBackend(
        backend, "glDeleteRenderbuffers");
    MosaicGLuint framebuffer = backend.framebuffer;
    MosaicGLuint colorTexture = backend.colorTexture;
    MosaicGLuint depthStencil = backend.depthStencilRenderbuffer;
    if (framebuffer != 0 && deleteFramebuffers != NULL) deleteFramebuffers(1, &framebuffer);
    if (colorTexture != 0 && deleteTextures != NULL) deleteTextures(1, &colorTexture);
    if (depthStencil != 0 && deleteRenderbuffers != NULL) deleteRenderbuffers(1, &depthStencil);

    backend.framebuffer = 0;
    backend.colorTexture = 0;
    backend.depthStencilRenderbuffer = 0;
    backend.framebufferReady = NO;
    backend.hasDepthStencil = NO;
    if (previous != backend.eaglContext) [EAGLContext setCurrentContext:previous];
}

static BOOL MosaicCreateFramebufferIfNeeded(MOSAICOpenGLBackendState* backend) {
    if (backend == nil) return NO;
    if (backend.backendID == MOSAICGraphicsBackendANGLE) {
        if (backend.angleContext == nil || !MosaicANGLEMakeCurrent(backend.angleContext)) return NO;
        backend.framebuffer = 0;
        backend.framebufferReady = backend.angleContext.surface != NULL;
        backend.hasDepthStencil = backend.angleContext.hasDepthStencil;
        return backend.framebufferReady;
    }
    if (backend.eaglContext == nil) return NO;
    if (backend.framebufferReady) return YES;
    if (![EAGLContext setCurrentContext:backend.eaglContext]) return NO;

    typedef void (*GenProc)(MosaicGLsizei, MosaicGLuint*);
    typedef void (*BindProc)(MosaicGLenum, MosaicGLuint);
    typedef void (*TexParamProc)(MosaicGLenum, MosaicGLenum, MosaicGLint);
    typedef void (*TexImageProc)(MosaicGLenum, MosaicGLint, MosaicGLint,
                                 MosaicGLsizei, MosaicGLsizei, MosaicGLint,
                                 MosaicGLenum, MosaicGLenum, const MosaicGLvoid*);
    typedef void (*FramebufferTextureProc)(MosaicGLenum, MosaicGLenum,
                                           MosaicGLenum, MosaicGLuint, MosaicGLint);
    typedef void (*RenderbufferStorageProc)(MosaicGLenum, MosaicGLenum,
                                            MosaicGLsizei, MosaicGLsizei);
    typedef void (*FramebufferRenderbufferProc)(MosaicGLenum, MosaicGLenum,
                                                MosaicGLenum, MosaicGLuint);
    typedef MosaicGLenum (*CheckFramebufferProc)(MosaicGLenum);

    GenProc genFramebuffers = (GenProc)MosaicResolveOpenGLSymbolForBackend(backend, "glGenFramebuffers");
    BindProc bindFramebuffer = (BindProc)MosaicResolveOpenGLSymbolForBackend(backend, "glBindFramebuffer");
    GenProc genTextures = (GenProc)MosaicResolveOpenGLSymbolForBackend(backend, "glGenTextures");
    BindProc bindTexture = (BindProc)MosaicResolveOpenGLSymbolForBackend(backend, "glBindTexture");
    TexParamProc texParameteri = (TexParamProc)MosaicResolveOpenGLSymbolForBackend(backend, "glTexParameteri");
    TexImageProc texImage2D = (TexImageProc)MosaicResolveOpenGLSymbolForBackend(backend, "glTexImage2D");
    FramebufferTextureProc framebufferTexture2D =
        (FramebufferTextureProc)MosaicResolveOpenGLSymbolForBackend(backend, "glFramebufferTexture2D");
    GenProc genRenderbuffers = (GenProc)MosaicResolveOpenGLSymbolForBackend(backend, "glGenRenderbuffers");
    BindProc bindRenderbuffer = (BindProc)MosaicResolveOpenGLSymbolForBackend(backend, "glBindRenderbuffer");
    RenderbufferStorageProc renderbufferStorage =
        (RenderbufferStorageProc)MosaicResolveOpenGLSymbolForBackend(backend, "glRenderbufferStorage");
    FramebufferRenderbufferProc framebufferRenderbuffer =
        (FramebufferRenderbufferProc)MosaicResolveOpenGLSymbolForBackend(backend, "glFramebufferRenderbuffer");
    CheckFramebufferProc checkFramebuffer =
        (CheckFramebufferProc)MosaicResolveOpenGLSymbolForBackend(backend, "glCheckFramebufferStatus");

    if (genFramebuffers == NULL || bindFramebuffer == NULL || genTextures == NULL ||
        bindTexture == NULL || texParameteri == NULL || texImage2D == NULL ||
        framebufferTexture2D == NULL || checkFramebuffer == NULL) {
        if (!backend.loggedFrameSkip) {
            backend.loggedFrameSkip = YES;
            MosaicLogOpenGLState("required GLES framebuffer entry points unavailable");
        }
        return NO;
    }

    MosaicGLuint framebuffer = 0;
    MosaicGLuint colorTexture = 0;
    genFramebuffers(1, &framebuffer);
    backend.framebuffer = framebuffer;
    bindFramebuffer(kMosaicGLFramebuffer, framebuffer);
    genTextures(1, &colorTexture);
    backend.colorTexture = colorTexture;
    bindTexture(kMosaicGLTexture2D, colorTexture);
    texParameteri(kMosaicGLTexture2D, 0x2801, 0x2601);
    texParameteri(kMosaicGLTexture2D, 0x2800, 0x2601);
    texImage2D(kMosaicGLTexture2D, 0, kMosaicGLRGBA,
               backend.width, backend.height, 0,
               kMosaicGLRGBA, kMosaicGLUnsignedByte, NULL);
    framebufferTexture2D(kMosaicGLFramebuffer, kMosaicGLColorAttachment0,
                         kMosaicGLTexture2D, colorTexture, 0);

    if (genRenderbuffers != NULL && bindRenderbuffer != NULL &&
        renderbufferStorage != NULL && framebufferRenderbuffer != NULL) {
        MosaicGLuint depthStencil = 0;
        genRenderbuffers(1, &depthStencil);
        backend.depthStencilRenderbuffer = depthStencil;
        bindRenderbuffer(kMosaicGLRenderbuffer, depthStencil);
        renderbufferStorage(kMosaicGLRenderbuffer, kMosaicGLDepth24Stencil8,
                            backend.width, backend.height);
        framebufferRenderbuffer(kMosaicGLFramebuffer, kMosaicGLDepthAttachment,
                                kMosaicGLRenderbuffer, depthStencil);
        framebufferRenderbuffer(kMosaicGLFramebuffer, kMosaicGLStencilAttachment,
                                kMosaicGLRenderbuffer, depthStencil);
    }

    MosaicGLenum status = checkFramebuffer(kMosaicGLFramebuffer);
    backend.framebufferReady = status == kMosaicGLFramebufferComplete;
    backend.hasDepthStencil = backend.framebufferReady && backend.depthStencilRenderbuffer != 0;
    if (!backend.framebufferReady && backend.depthStencilRenderbuffer != 0) {
        if (framebufferRenderbuffer != NULL) {
            framebufferRenderbuffer(kMosaicGLFramebuffer, kMosaicGLDepthAttachment,
                                    kMosaicGLRenderbuffer, 0);
            framebufferRenderbuffer(kMosaicGLFramebuffer, kMosaicGLStencilAttachment,
                                    kMosaicGLRenderbuffer, 0);
        }
        typedef void (*DeleteProc)(MosaicGLsizei, const MosaicGLuint*);
        DeleteProc deleteRenderbuffers = (DeleteProc)MosaicResolveOpenGLSymbolForBackend(
            backend, "glDeleteRenderbuffers");
        MosaicGLuint depthStencil = backend.depthStencilRenderbuffer;
        if (deleteRenderbuffers != NULL) deleteRenderbuffers(1, &depthStencil);
        backend.depthStencilRenderbuffer = 0;
        status = checkFramebuffer(kMosaicGLFramebuffer);
        backend.framebufferReady = status == kMosaicGLFramebufferComplete;
        backend.hasDepthStencil = NO;
    }

    if (!backend.loggedContextState) {
        backend.loggedContextState = YES;
        char message[224];
        snprintf(message, sizeof(message),
                 "backend=%s context=%p EAGL API=%lu framebuffer %s %dx%d depthStencil=%s status=0x%04x",
                 MOSAICGraphicsBackendGetName(backend.backendID),
                 (__bridge void*)backend.eaglContext,
                 (unsigned long)backend.eaglContext.API,
                 backend.framebufferReady ? "ready" : "incomplete",
                 backend.width, backend.height,
                 backend.hasDepthStencil ? "24/8" : "none",
                 status);
        MosaicLogOpenGLState(message);
    }
    return backend.framebufferReady;
}

static NSString* MosaicFramePath(void) {
    const char* rawKey = getenv("MOSAIC_GUEST_FRAME_KEY");
    NSString* key = [NSString stringWithUTF8String:rawKey ?: ""];
    if (key.length == 0) key = [NSString stringWithFormat:@"pid-%d", getpid()];
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* safe = [NSMutableString string];
    for (NSUInteger index = 0; index < key.length; ++index) {
        unichar character = [key characterAtIndex:index];
        if ([allowed characterIsMember:character]) [safe appendFormat:@"%C", character];
    }
    NSURL* groupURL = MosaicRunnerContainerURL();
    if (groupURL == nil) {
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

static void MosaicEncodeAndPublishFrame(const uint8_t* source,
                                        size_t byteCount,
                                        size_t rowBytes,
                                        int width,
                                        int height) {
    if (source == NULL || byteCount == 0 || width <= 0 || height <= 0) return;
    uint8_t* pixels = (uint8_t*)malloc(byteCount);
    uint8_t* row = (uint8_t*)malloc(rowBytes);
    if (pixels == NULL || row == NULL) {
        free(pixels);
        free(row);
        return;
    }
    memcpy(pixels, source, byteCount);
    for (int y = 0; y < height / 2; ++y) {
        uint8_t* top = pixels + (size_t)y * rowBytes;
        uint8_t* bottom = pixels + (size_t)(height - y - 1) * rowBytes;
        memcpy(row, top, rowBytes);
        memcpy(top, bottom, rowBytes);
        memcpy(bottom, row, rowBytes);
    }
    free(row);

    CGDataProviderRef provider = CGDataProviderCreateWithData(
        NULL, pixels, byteCount, MosaicReleaseFrameProvider);
    CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
    CGImageRef image = provider != NULL && colorSpace != NULL
        ? CGImageCreate(width, height, 8, 32, rowBytes, colorSpace,
                        kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big,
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
            if ([png writeToFile:path atomically:YES]) {
                if (!MosaicLoggedFramePublish) {
                    MosaicLoggedFramePublish = YES;
                    char message[512];
                    snprintf(message, sizeof(message), "frame PNG published: %s",
                             path.fileSystemRepresentation);
                    MosaicLogOpenGLState(message);
                }
                fprintf(stdout, "__MOSAIC_FRAME__%s\n", path.fileSystemRepresentation);
                fflush(stdout);
            }
        }
        CFRelease(destination);
    }
    if (image != NULL) CFRelease(image);
    if (colorSpace != NULL) CGColorSpaceRelease(colorSpace);
    if (provider != NULL) CGDataProviderRelease(provider);
    else free(pixels);
}

static void MosaicPublishFramebuffer(MOSAICOpenGLBackendState* backend) {
    MosaicPollInputEvents();
    if (backend == nil || !backend.framebufferReady || !MosaicMakeBackendCurrent(backend)) {
        if (backend != nil && !backend.loggedFrameSkip) {
            backend.loggedFrameSkip = YES;
            MosaicLogOpenGLState("flush skipped: context drawable is not ready");
        }
        return;
    }

    CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();
    CFTimeInterval frameInterval = kMosaicFrameInterval;
    if (@available(iOS 11.0, *)) {
        NSProcessInfoThermalState thermalState = NSProcessInfo.processInfo.thermalState;
        if (thermalState == NSProcessInfoThermalStateSerious) frameInterval = 1.0 / 8.0;
        else if (thermalState == NSProcessInfoThermalStateCritical) frameInterval = 1.0 / 4.0;
        if (frameInterval != kMosaicFrameInterval && !MosaicLoggedThermalThrottle) {
            MosaicLoggedThermalThrottle = YES;
            MosaicLogOpenGLState("thermal state elevated; frame stream throttled");
        }
    }
    if (backend.lastFrameTime > 0.0 && now - backend.lastFrameTime < frameInterval) return;
    backend.lastFrameTime = now;

    typedef void (*BindProc)(MosaicGLenum, MosaicGLuint);
    typedef void (*ReadPixelsProc)(MosaicGLint, MosaicGLint, MosaicGLsizei,
                                   MosaicGLsizei, MosaicGLenum, MosaicGLenum,
                                   MosaicGLvoid*);
    BindProc bindFramebuffer = (BindProc)MosaicResolveOpenGLSymbolForBackend(
        backend, "glBindFramebuffer");
    ReadPixelsProc readPixels = (ReadPixelsProc)MosaicResolveOpenGLSymbolForBackend(
        backend, "glReadPixels");
    if (bindFramebuffer == NULL || readPixels == NULL) return;
    bindFramebuffer(kMosaicGLFramebuffer, backend.framebuffer);

    const size_t rowBytes = (size_t)backend.width * 4;
    if (rowBytes == 0 || (size_t)backend.height > SIZE_MAX / rowBytes) return;
    const size_t byteCount = rowBytes * (size_t)backend.height;
    if (backend->readbackCapacity < byteCount) {
        uint8_t* grown = (uint8_t*)realloc(backend->readbackPixels, byteCount);
        if (grown == NULL) return;
        backend->readbackPixels = grown;
        backend->readbackCapacity = byteCount;
    }
    readPixels(0, 0, backend.width, backend.height,
               kMosaicGLRGBA, kMosaicGLUnsignedByte, backend->readbackPixels);

    uint64_t pixelHash = 1469598103934665603ULL;
    for (size_t index = 0; index < byteCount; index += 16) {
        pixelHash ^= backend->readbackPixels[index];
        pixelHash *= 1099511628211ULL;
    }
    if (backend->lastPixelHashValid && pixelHash == backend->lastPixelHash) return;
    backend->lastPixelHash = pixelHash;
    backend->lastPixelHashValid = YES;

    if (!__sync_bool_compare_and_swap(&MosaicFrameEncodeBusy, 0, 1)) return;
    if (MosaicEncodeCapacity < byteCount) {
        uint8_t* grown = (uint8_t*)realloc(MosaicEncodePixels, byteCount);
        if (grown == NULL) {
            __sync_lock_release(&MosaicFrameEncodeBusy);
            return;
        }
        MosaicEncodePixels = grown;
        MosaicEncodeCapacity = byteCount;
    }
    memcpy(MosaicEncodePixels, backend->readbackPixels, byteCount);
    const int width = backend.width;
    const int height = backend.height;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        MosaicEncodeAndPublishFrame(MosaicEncodePixels, byteCount, rowBytes, width, height);
        __sync_lock_release(&MosaicFrameEncodeBusy);
    });
}

__attribute__((visibility("default")))
void MosaicOpenGLContextConfigure(void* contextPointer, void* shareContextPointer) {
    id context = (__bridge id)contextPointer;
    id shareContext = (__bridge id)shareContextPointer;
    if (context == nil) return;
    objc_setAssociatedObject(context, &kMosaicOpenGLShareContextKey, shareContext,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

__attribute__((visibility("default")))
void MosaicOpenGLContextSetDrawableSize(void* contextPointer, double width, double height) {
    id context = (__bridge id)contextPointer;
    if (context == nil || !isfinite(width) || !isfinite(height) ||
        width < 1.0 || height < 1.0) return;
    const int newWidth = (int)MIN((double)kMosaicMaximumFramebufferExtent, ceil(width));
    const int newHeight = (int)MIN((double)kMosaicMaximumFramebufferExtent, ceil(height));
    MOSAICOpenGLBackendState* backend = MosaicBackendForContext(context, YES);
    if (backend == nil || (backend.width == newWidth && backend.height == newHeight)) return;

    if (backend.backendID == MOSAICGraphicsBackendANGLE) {
        if (!MosaicANGLEResize(backend.angleContext, newWidth, newHeight)) {
            backend.framebufferReady = NO;
            MosaicLogOpenGLState("ANGLE pbuffer resize failed");
            return;
        }
        backend.width = newWidth;
        backend.height = newHeight;
        backend.framebuffer = 0;
        backend.framebufferReady = YES;
        backend.hasDepthStencil = backend.angleContext.hasDepthStencil;
    } else {
        MosaicDeleteFramebufferObjects(backend);
        backend.width = newWidth;
        backend.height = newHeight;
    }
    backend->lastPixelHashValid = NO;
}

__attribute__((visibility("default")))
BOOL MosaicOpenGLContextMakeCurrent(void* contextPointer) {
    id context = (__bridge id)contextPointer;
    MOSAICOpenGLBackendState* backend = MosaicBackendForContext(context, YES);
    if (backend == nil || !MosaicMakeBackendCurrent(backend)) return NO;
    if (!MosaicCreateFramebufferIfNeeded(backend)) return NO;
    NSThread.currentThread.threadDictionary[kMosaicCurrentBackendThreadKey] = backend;

    typedef void (*BindProc)(MosaicGLenum, MosaicGLuint);
    typedef void (*ViewportProc)(MosaicGLint, MosaicGLint, MosaicGLsizei, MosaicGLsizei);
    BindProc bindFramebuffer = (BindProc)MosaicResolveOpenGLSymbolForBackend(
        backend, "glBindFramebuffer");
    ViewportProc viewport = (ViewportProc)MosaicResolveOpenGLSymbolForBackend(
        backend, "glViewport");
    if (bindFramebuffer != NULL) bindFramebuffer(kMosaicGLFramebuffer, backend.framebuffer);
    if (viewport != NULL) viewport(0, 0, backend.width, backend.height);
    return YES;
}

__attribute__((visibility("default")))
void MosaicOpenGLContextClearCurrentTarget(void) {
    MOSAICOpenGLBackendState* backend = MosaicCurrentBackend();
    [NSThread.currentThread.threadDictionary removeObjectForKey:kMosaicCurrentBackendThreadKey];
    if (backend != nil && backend.backendID == MOSAICGraphicsBackendANGLE) {
        MosaicANGLEClearCurrent();
    } else {
        [EAGLContext setCurrentContext:nil];
    }
    (void)MOSAICGraphicsSetCurrentBackendForAPI(
        MOSAICGraphicsAPIOpenGL, MOSAIC_GRAPHICS_BACKEND_AUTOMATIC);
}

__attribute__((visibility("default")))
unsigned int MosaicOpenGLDefaultFramebuffer(void) {
    MOSAICOpenGLBackendState* backend = MosaicCurrentBackend();
    return backend != nil && backend.framebufferReady ? backend.framebuffer : 0;
}

__attribute__((visibility("default")))
unsigned int MosaicOpenGLContextDefaultFramebuffer(void* contextPointer) {
    id context = (__bridge id)contextPointer;
    MOSAICOpenGLBackendState* backend = MosaicBackendForContext(context, NO);
    // Accessors used by QOpenGLContext::defaultFramebufferObject() must never
    // switch EAGL current state. The FBO is created transactionally by
    // MosaicOpenGLContextMakeCurrent before Qt can issue rendering commands.
    return backend != nil && backend.framebufferReady ? backend.framebuffer : 0;
}

__attribute__((visibility("default")))
BOOL MosaicOpenGLContextHasDepthStencil(void* contextPointer) {
    id context = (__bridge id)contextPointer;
    MOSAICOpenGLBackendState* backend = MosaicBackendForContext(context, YES);
    if (backend == nil) return NO;
    if (backend.backendID == MOSAICGraphicsBackendANGLE) {
        return backend.angleContext != nil && backend.angleContext.hasDepthStencil;
    }
    if (!backend.framebufferReady) {
        EAGLContext* previous = [EAGLContext currentContext];
        MosaicCreateFramebufferIfNeeded(backend);
        if (previous != backend.eaglContext) [EAGLContext setCurrentContext:previous];
    }
    return backend.hasDepthStencil;
}

__attribute__((visibility("default")))
uint32_t MosaicOpenGLContextBackend(void* contextPointer) {
    id context = (__bridge id)contextPointer;
    MOSAICOpenGLBackendState* backend = MosaicBackendForContext(context, NO);
    return backend != nil ? backend.backendID : MOSAIC_GRAPHICS_BACKEND_AUTOMATIC;
}

__attribute__((visibility("default")))
void MosaicOpenGLContextFlush(void* contextPointer) {
    id context = (__bridge id)contextPointer;
    MOSAICOpenGLBackendState* backend = MosaicBackendForContext(context, NO);
    if (backend == nil) return;
    if (!backend.loggedFlush) {
        backend.loggedFlush = YES;
        char message[160];
        snprintf(message, sizeof(message), "flushBuffer backend=%s",
                 MOSAICGraphicsBackendGetName(backend.backendID));
        MosaicLogOpenGLState(message);
    }
    if (!MosaicOpenGLContextMakeCurrent(contextPointer)) return;
    MosaicPublishFramebuffer(backend);
}

__attribute__((visibility("default")))
void MosaicOpenGLContextUpdate(void* contextPointer) {
    (void)MosaicOpenGLContextMakeCurrent(contextPointer);
}

__attribute__((visibility("default")))
void MosaicOpenGLContextSetValues(void* contextPointer, const MosaicGLint* values,
                                  NSInteger parameter) {
    (void)contextPointer;
    (void)values;
    (void)parameter;
    // Parameter state is owned by the NSOpenGLContext semantic surface. Host
    // providers receive only parameters with a concrete backend-side effect.
}

// Class identities only. Their behavioral surface is installed centrally by
// MosaicAppKitQtOpenGL.inc so there is exactly one source of Objective-C
// semantics instead of a second set of fallback implementations here.
@interface NSOpenGLPixelFormat : MOSAICAppKitStub @end
@implementation NSOpenGLPixelFormat @end

@interface NSOpenGLContext : MOSAICAppKitStub @end
@implementation NSOpenGLContext @end
