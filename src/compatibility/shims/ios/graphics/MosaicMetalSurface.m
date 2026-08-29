/*
 * Mosaic — Metal surface bridge
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: captures guest CAMetalLayer drawables into IOSurface-backed textures.
 * Changelog:
 * - 2026-08-28 — add the cross-process Metal presentation bridge.
 */

#import <Foundation/Foundation.h>
#import <IOSurface/IOSurfaceRef.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include <objc/runtime.h>
#include <stdio.h>

static NSObject* MosaicMetalSurfaceLock;
static id<MTLDevice> MosaicMetalDevice;
static id<MTLCommandQueue> MosaicMetalCommandQueue;
static IOSurfaceRef MosaicMetalSurfaces[2];
static id<MTLTexture> MosaicMetalTextures[2];
static size_t MosaicMetalWidth;
static size_t MosaicMetalHeight;
static NSUInteger MosaicMetalSurfaceIndex;
static BOOL MosaicMetalSurfaceLogged;
static BOOL MosaicMetalLayerCaptureInstalled;
static BOOL MosaicMetalCommandBufferCaptureInstalled;

static NSString* MosaicMetalKey(void) {
    const char* rawKey = getenv("MOSAIC_GUEST_FRAME_KEY");
    NSString* key = [NSString stringWithUTF8String:rawKey ?: ""];
    return key.length > 0 ? key : [NSString stringWithFormat:@"pid-%d", getpid()];
}

static IOSurfaceRef MosaicCreateSurface(size_t width, size_t height) {
    NSDictionary* properties = @{
        (__bridge NSString*)kIOSurfaceWidth: @(width),
        (__bridge NSString*)kIOSurfaceHeight: @(height),
        (__bridge NSString*)kIOSurfaceBytesPerElement: @4,
        (__bridge NSString*)kIOSurfaceBytesPerRow: @(width * 4),
        (__bridge NSString*)kIOSurfaceAllocSize: @(width * height * 4),
        (__bridge NSString*)kIOSurfacePixelFormat: @((uint32_t)0x42475241), // BGRA
        (__bridge NSString*)kIOSurfaceIsGlobal: @YES,
    };
    return IOSurfaceCreate((__bridge CFDictionaryRef)properties);
}

static BOOL MosaicPrepareSurfaces(size_t width, size_t height) {
    if (MosaicMetalDevice == nil) {
        MosaicMetalDevice = MTLCreateSystemDefaultDevice();
    }
    if (MosaicMetalCommandQueue == nil) {
        MosaicMetalCommandQueue = [MosaicMetalDevice newCommandQueue];
    }
    if (MosaicMetalDevice == nil || MosaicMetalCommandQueue == nil) {
        return NO;
    }
    if (MosaicMetalWidth == width && MosaicMetalHeight == height &&
        MosaicMetalSurfaces[0] != NULL && MosaicMetalSurfaces[1] != NULL &&
        MosaicMetalTextures[0] != nil && MosaicMetalTextures[1] != nil) {
        return YES;
    }

    for (NSUInteger index = 0; index < 2; ++index) {
        MosaicMetalTextures[index] = nil;
        if (MosaicMetalSurfaces[index] != NULL) {
            CFRelease(MosaicMetalSurfaces[index]);
            MosaicMetalSurfaces[index] = NULL;
        }
    }

    MTLTextureDescriptor* descriptor = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                     width:width
                                    height:height
                                 mipmapped:NO];
    descriptor.storageMode = MTLStorageModeShared;
    descriptor.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    for (NSUInteger index = 0; index < 2; ++index) {
        MosaicMetalSurfaces[index] = MosaicCreateSurface(width, height);
        if (MosaicMetalSurfaces[index] == NULL) {
            return NO;
        }
        MosaicMetalTextures[index] = [MosaicMetalDevice
            newTextureWithDescriptor:descriptor
                           iosurface:MosaicMetalSurfaces[index]
                               plane:0];
        if (MosaicMetalTextures[index] == nil) {
            return NO;
        }
    }
    MosaicMetalWidth = width;
    MosaicMetalHeight = height;
    MosaicMetalSurfaceIndex = 0;
    return YES;
}

static void MosaicPublishMetalSurface(IOSurfaceID surfaceID,
                                      size_t width,
                                      size_t height) {
    fprintf(stdout, "__MOSAIC_METAL_SURFACE__%u,%zu,%zu,%s\n",
            (unsigned int)surfaceID, width, height, MosaicMetalKey().UTF8String);
    fflush(stdout);
    if (!MosaicMetalSurfaceLogged) {
        MosaicMetalSurfaceLogged = YES;
        fprintf(stderr, "[MosaicMetal] IOSurface bridge active id=%u size=%zux%zu\n",
                (unsigned int)surfaceID, width, height);
        fflush(stderr);
    }
}

static BOOL MosaicEncodeDrawableCopy(id commandBuffer, id drawable) {
    if (drawable == nil || ![drawable respondsToSelector:@selector(texture)]) {
        return NO;
    }
    id<MTLTexture> source = [drawable texture];
    if (source == nil || source.pixelFormat != MTLPixelFormatBGRA8Unorm ||
        source.width == 0 || source.height == 0) {
        return NO;
    }

    if (!MosaicPrepareSurfaces(source.width, source.height) || commandBuffer == nil) {
        return NO;
    }
    MosaicMetalSurfaceIndex = (MosaicMetalSurfaceIndex + 1) % 2;
    const NSUInteger index = MosaicMetalSurfaceIndex;
    id<MTLBlitCommandEncoder> blit = [commandBuffer blitCommandEncoder];
    if (blit == nil) {
        return NO;
    }
    [blit copyFromTexture:source
              sourceSlice:0
              sourceLevel:0
             sourceOrigin:MTLOriginMake(0, 0, 0)
               sourceSize:MTLSizeMake(source.width, source.height, 1)
                toTexture:MosaicMetalTextures[index]
         destinationSlice:0
         destinationLevel:0
        destinationOrigin:MTLOriginMake(0, 0, 0)];
    [blit endEncoding];
    const IOSurfaceID surfaceID = IOSurfaceGetID(MosaicMetalSurfaces[index]);
    const size_t width = MosaicMetalWidth;
    const size_t height = MosaicMetalHeight;
    [commandBuffer addCompletedHandler:^(id<MTLCommandBuffer> completedBuffer) {
        if (completedBuffer.status == MTLCommandBufferStatusCompleted) {
            MosaicPublishMetalSurface(surfaceID, width, height);
        }
    }];
    return YES;
}

static void MosaicCaptureDrawable(id drawable) {
    if (drawable == nil || ![drawable respondsToSelector:@selector(texture)]) {
        return;
    }
    id<MTLTexture> source = [drawable texture];
    if (source == nil || source.width == 0 || source.height == 0 ||
        MosaicMetalCommandQueue == nil) {
        return;
    }
    @synchronized (MosaicMetalSurfaceLock) {
        id<MTLCommandBuffer> commandBuffer = [MosaicMetalCommandQueue commandBuffer];
        if (MosaicEncodeDrawableCopy(commandBuffer, drawable)) {
            [commandBuffer commit];
        }
    }
}

typedef void (*MosaicMetalPresentFunction)(id, SEL, id);
static MosaicMetalPresentFunction MosaicOriginalPresentDrawable;
static MosaicMetalPresentFunction MosaicOriginalCommandBufferPresentDrawable;

static void MosaicPresentDrawable(id layer, SEL selector, id drawable) {
    MosaicOriginalPresentDrawable(layer, selector, drawable);
    MosaicCaptureDrawable(drawable);
}

static void MosaicPresentDrawableOnCommandBuffer(id commandBuffer,
                                                 SEL selector,
                                                 id drawable) {
    MosaicOriginalCommandBufferPresentDrawable(commandBuffer, selector, drawable);
    // Qt encodes its scene and presentation on this same command buffer. The
    // copy is appended after presentDrawable:, so it observes the completed
    // guest rendering and is committed by Qt's original caller.
    @synchronized (MosaicMetalSurfaceLock) {
        MosaicEncodeDrawableCopy(commandBuffer, drawable);
    }
}

static void MosaicInstallMetalCapture(void) {
    Class layerClass = NSClassFromString(@"CAMetalLayer");
    Method presentMethod = layerClass != Nil
        ? class_getInstanceMethod(layerClass, @selector(presentDrawable:)) : NULL;
    if (!MosaicMetalLayerCaptureInstalled && presentMethod != NULL) {
        MosaicOriginalPresentDrawable =
            (MosaicMetalPresentFunction)method_getImplementation(presentMethod);
        method_setImplementation(presentMethod, (IMP)MosaicPresentDrawable);
        MosaicMetalLayerCaptureInstalled = YES;
    }

    if (MosaicMetalDevice == nil) {
        MosaicMetalDevice = MTLCreateSystemDefaultDevice();
    }
    if (MosaicMetalDevice == nil || MosaicMetalCommandBufferCaptureInstalled) {
        return;
    }
    id<MTLCommandQueue> queue = [MosaicMetalDevice newCommandQueue];
    id<MTLCommandBuffer> commandBuffer = [queue commandBuffer];
    Class commandBufferClass = commandBuffer != nil
        ? object_getClass(commandBuffer) : Nil;
    Method commandPresentMethod = commandBufferClass != Nil
        ? class_getInstanceMethod(commandBufferClass, @selector(presentDrawable:)) : NULL;
    if (commandPresentMethod == NULL) {
        return;
    }
    MosaicOriginalCommandBufferPresentDrawable =
        (MosaicMetalPresentFunction)method_getImplementation(commandPresentMethod);
    method_setImplementation(commandPresentMethod,
                             (IMP)MosaicPresentDrawableOnCommandBuffer);
    MosaicMetalCommandBufferCaptureInstalled = YES;
    fprintf(stderr, "[MosaicMetal] command-buffer capture active class=%s\n",
            class_getName(commandBufferClass));
    fflush(stderr);
}

void MosaicEnsureMetalCapture(void) {
    if (MosaicMetalSurfaceLock == nil) {
        MosaicMetalSurfaceLock = [NSObject new];
    }
    @synchronized (MosaicMetalSurfaceLock) {
        MosaicInstallMetalCapture();
    }
}

__attribute__((constructor))
static void MosaicMetalSurfaceInitialize(void) {
    MosaicMetalSurfaceLock = [NSObject new];
    // CAMetalLayer is often registered only after Qt loads QCocoa. The real
    // installation is retried from MosaicTrackGuestLayer at that point.
}
