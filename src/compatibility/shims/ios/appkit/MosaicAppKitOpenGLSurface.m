/*
 * Mosaic — QPA OpenGL IOSurface presentation bridge
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: exports a window-neutral NSOpenGLContext readback primitive for the
 * native Qt QPA. The AppKit GL backend owns rendering; this bridge only copies
 * the current framebuffer into a per-context double-buffered IOSurface so the
 * QPA can attach that frame to the exact QWindow being swapped.
 * Changelog:
 * - 2026-08-30 — emit a durable readiness marker for physical-device FreeCAD validation.
 * - 2026-08-30 — add QPA-scoped BGRA IOSurface readback and frame pacing.
 */

#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <objc/runtime.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void MosaicOpenGLContextMakeCurrent(void* contextPointer);
extern void* MosaicOpenGLESResolve(const char* name);
extern unsigned int MosaicOpenGLDefaultFramebuffer(void);

typedef unsigned int MosaicGLenum;
typedef unsigned int MosaicGLuint;
typedef int MosaicGLint;
typedef int MosaicGLsizei;
typedef void MosaicGLvoid;

typedef void (*MosaicGLBindFramebufferProc)(MosaicGLenum, MosaicGLuint);
typedef void (*MosaicGLReadPixelsProc)(MosaicGLint, MosaicGLint,
                                       MosaicGLsizei, MosaicGLsizei,
                                       MosaicGLenum, MosaicGLenum,
                                       MosaicGLvoid*);

static const MosaicGLenum kMosaicGLFramebuffer = 0x8D40;
static const MosaicGLenum kMosaicGLRGBA = 0x1908;
static const MosaicGLenum kMosaicGLUnsignedByte = 0x1401;
static const uint32_t kMosaicMaximumExtent = 8192;
static const CFTimeInterval kMosaicQPAFrameInterval = 1.0 / 30.0;
static char kMosaicQPAOpenGLSurfaceStateKey;

@interface MOSAICQPAOpenGLSurfaceState : NSObject {
@public
    uint8_t* readbackPixels;
    size_t readbackCapacity;
    IOSurfaceRef surfaces[2];
    size_t nextSurface;
    uint32_t width;
    uint32_t height;
    uint64_t lastPixelHash;
    BOOL lastPixelHashValid;
    IOSurfaceID lastSurfaceID;
    CFAbsoluteTime lastFrameTime;
    BOOL loggedReady;
}
@end

@implementation MOSAICQPAOpenGLSurfaceState

- (instancetype)init {
    self = [super init];
    if (self != nil) {
        surfaces[0] = NULL;
        surfaces[1] = NULL;
    }
    return self;
}

- (void)dealloc {
    free(readbackPixels);
    readbackPixels = NULL;
    readbackCapacity = 0;
    for (size_t index = 0; index < 2; ++index) {
        if (surfaces[index] != NULL) {
            CFRelease(surfaces[index]);
            surfaces[index] = NULL;
        }
    }
}

@end

static MOSAICQPAOpenGLSurfaceState* MosaicQPAStateForContext(id context) {
    if (context == nil) return nil;
    MOSAICQPAOpenGLSurfaceState* state =
        objc_getAssociatedObject(context, &kMosaicQPAOpenGLSurfaceStateKey);
    if (state != nil) return state;
    @synchronized (context) {
        state = objc_getAssociatedObject(context, &kMosaicQPAOpenGLSurfaceStateKey);
        if (state == nil) {
            state = [[MOSAICQPAOpenGLSurfaceState alloc] init];
            objc_setAssociatedObject(context, &kMosaicQPAOpenGLSurfaceStateKey,
                                     state, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        }
    }
    return state;
}

static void MosaicQPAResetSurfaces(MOSAICQPAOpenGLSurfaceState* state) {
    if (state == nil) return;
    for (size_t index = 0; index < 2; ++index) {
        if (state->surfaces[index] != NULL) {
            CFRelease(state->surfaces[index]);
            state->surfaces[index] = NULL;
        }
    }
    state->nextSurface = 0;
    state->lastSurfaceID = 0;
    state->lastPixelHashValid = NO;
}

static BOOL MosaicQPAEnsureSurfaces(MOSAICQPAOpenGLSurfaceState* state,
                                    uint32_t width,
                                    uint32_t height) {
    if (state == nil || width == 0 || height == 0 ||
        width > kMosaicMaximumExtent || height > kMosaicMaximumExtent) return NO;
    if (state->width == width && state->height == height &&
        state->surfaces[0] != NULL && state->surfaces[1] != NULL) return YES;

    MosaicQPAResetSurfaces(state);
    const size_t rowBytes = (size_t)width * 4u;
    if (rowBytes == 0 || (size_t)height > SIZE_MAX / rowBytes) return NO;
    const size_t byteCount = rowBytes * (size_t)height;
    NSDictionary* properties = @{
        (NSString*)kIOSurfaceWidth: @(width),
        (NSString*)kIOSurfaceHeight: @(height),
        (NSString*)kIOSurfaceBytesPerElement: @4,
        (NSString*)kIOSurfaceBytesPerRow: @(rowBytes),
        (NSString*)kIOSurfaceAllocSize: @(byteCount),
        (NSString*)kIOSurfacePixelFormat: @((uint32_t)'BGRA'),
        (NSString*)kIOSurfaceIsGlobal: @YES,
    };
    state->surfaces[0] = IOSurfaceCreate((__bridge CFDictionaryRef)properties);
    state->surfaces[1] = IOSurfaceCreate((__bridge CFDictionaryRef)properties);
    if (state->surfaces[0] == NULL || state->surfaces[1] == NULL) {
        MosaicQPAResetSurfaces(state);
        return NO;
    }
    state->width = width;
    state->height = height;
    return YES;
}

static CFTimeInterval MosaicQPAFrameInterval(void) {
    CFTimeInterval interval = kMosaicQPAFrameInterval;
    if (@available(iOS 11.0, *)) {
        const NSProcessInfoThermalState thermal = NSProcessInfo.processInfo.thermalState;
        if (thermal == NSProcessInfoThermalStateSerious) interval = 1.0 / 15.0;
        else if (thermal == NSProcessInfoThermalStateCritical) interval = 1.0 / 8.0;
    }
    return interval;
}

static uint64_t MosaicQPAHashPixels(const uint8_t* pixels, size_t byteCount) {
    uint64_t hash = 1469598103934665603ULL;
    for (size_t index = 0; index < byteCount; index += 16) {
        hash ^= pixels[index];
        hash *= 1099511628211ULL;
    }
    return hash;
}

static BOOL MosaicQPACopyRGBAIntoSurface(MOSAICQPAOpenGLSurfaceState* state,
                                         IOSurfaceRef surface,
                                         uint32_t width,
                                         uint32_t height) {
    if (state == nil || surface == NULL || state->readbackPixels == NULL) return NO;
    if (IOSurfaceLock(surface, 0, NULL) != kIOReturnSuccess) return NO;

    uint8_t* destination = (uint8_t*)IOSurfaceGetBaseAddress(surface);
    const size_t destinationStride = IOSurfaceGetBytesPerRow(surface);
    const size_t sourceStride = (size_t)width * 4u;
    BOOL copied = destination != NULL && destinationStride >= sourceStride;
    if (copied) {
        for (uint32_t y = 0; y < height; ++y) {
            const uint8_t* source = state->readbackPixels +
                (size_t)(height - y - 1u) * sourceStride;
            uint8_t* row = destination + (size_t)y * destinationStride;
            for (uint32_t x = 0; x < width; ++x) {
                const size_t offset = (size_t)x * 4u;
                row[offset + 0] = source[offset + 2];
                row[offset + 1] = source[offset + 1];
                row[offset + 2] = source[offset + 0];
                row[offset + 3] = source[offset + 3];
            }
        }
    }
    IOSurfaceUnlock(surface, 0, NULL);
    return copied;
}

__attribute__((visibility("default")))
uint32_t MosaicOpenGLContextCopyFrameToIOSurface(void* contextPointer,
                                                  uint32_t requestedWidth,
                                                  uint32_t requestedHeight,
                                                  uint32_t* outputWidth,
                                                  uint32_t* outputHeight) {
    if (outputWidth != NULL) *outputWidth = 0;
    if (outputHeight != NULL) *outputHeight = 0;
    if (contextPointer == NULL || requestedWidth == 0 || requestedHeight == 0 ||
        requestedWidth > kMosaicMaximumExtent || requestedHeight > kMosaicMaximumExtent) return 0;

    id context = (__bridge id)contextPointer;
    MOSAICQPAOpenGLSurfaceState* state = MosaicQPAStateForContext(context);
    if (state == nil) return 0;
    if (!MosaicQPAEnsureSurfaces(state, requestedWidth, requestedHeight)) return 0;

    if (outputWidth != NULL) *outputWidth = requestedWidth;
    if (outputHeight != NULL) *outputHeight = requestedHeight;

    const CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();
    if (state->lastSurfaceID != 0 && state->lastFrameTime > 0.0 &&
        now - state->lastFrameTime < MosaicQPAFrameInterval()) {
        return (uint32_t)state->lastSurfaceID;
    }

    MosaicOpenGLContextMakeCurrent(contextPointer);
    MosaicGLBindFramebufferProc bindFramebuffer =
        (MosaicGLBindFramebufferProc)MosaicOpenGLESResolve("glBindFramebuffer");
    MosaicGLReadPixelsProc readPixels =
        (MosaicGLReadPixelsProc)MosaicOpenGLESResolve("glReadPixels");
    if (bindFramebuffer == NULL || readPixels == NULL) return 0;

    const size_t rowBytes = (size_t)requestedWidth * 4u;
    if (rowBytes == 0 || (size_t)requestedHeight > SIZE_MAX / rowBytes) return 0;
    const size_t byteCount = rowBytes * (size_t)requestedHeight;
    if (state->readbackCapacity < byteCount) {
        uint8_t* grown = (uint8_t*)realloc(state->readbackPixels, byteCount);
        if (grown == NULL) return 0;
        state->readbackPixels = grown;
        state->readbackCapacity = byteCount;
    }

    bindFramebuffer(kMosaicGLFramebuffer, MosaicOpenGLDefaultFramebuffer());
    readPixels(0, 0, (MosaicGLsizei)requestedWidth, (MosaicGLsizei)requestedHeight,
               kMosaicGLRGBA, kMosaicGLUnsignedByte, state->readbackPixels);

    const uint64_t hash = MosaicQPAHashPixels(state->readbackPixels, byteCount);
    if (state->lastPixelHashValid && hash == state->lastPixelHash &&
        state->lastSurfaceID != 0) {
        state->lastFrameTime = now;
        return (uint32_t)state->lastSurfaceID;
    }

    IOSurfaceRef surface = state->surfaces[state->nextSurface];
    if (!MosaicQPACopyRGBAIntoSurface(state, surface, requestedWidth, requestedHeight)) return 0;
    state->nextSurface = (state->nextSurface + 1u) % 2u;
    state->lastPixelHash = hash;
    state->lastPixelHashValid = YES;
    state->lastSurfaceID = IOSurfaceGetID(surface);
    state->lastFrameTime = now;
    if (!state->loggedReady && state->lastSurfaceID != 0) {
        state->loggedReady = YES;
        fprintf(stderr,
                "[MosaicOpenGL] QPA IOSurface readback ready id=%u size=%ux%u\n",
                (unsigned int)state->lastSurfaceID,
                (unsigned int)requestedWidth,
                (unsigned int)requestedHeight);
        fflush(stderr);
    }
    return (uint32_t)state->lastSurfaceID;
}
