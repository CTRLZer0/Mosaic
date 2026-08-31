/*
 * Mosaic — Metal guest surface view
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: presents IOSurface-backed guest frames with the host Metal layer.
 * Changelog:
 * - 2026-08-31 — acknowledge cross-process frame consumption after Metal completion.
 * - 2026-08-31 — bind capability-scoped non-global IOSurfaces without lookup/copy.
 * - 2026-08-31 — never acquire a Metal drawable synchronously from a UIKit layout pass.
 * - 2026-08-31 — never block the main thread on nextDrawable while inactive.
 * - 2026-08-31 — fill guest window surfaces without a second aspect-fit.
 * - 2026-08-29 — use the unified aspect-fit viewport shared with guest input mapping.
 * - 2026-08-29 — harden IOSurface preview scaling and overflow checks.
 * - 2026-08-28 — add the native guest surface presentation view.
 */

#import "MosaicMetalSurfaceView.h"

#import <IOSurface/IOSurface.h>
#import <IOSurface/IOSurfaceRef.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include <math.h>
#include <mosaic/runtime/InputGeometry.h>

static const char kMosaicMetalSurfaceShader[] = R"MOSAIC_METAL(
#include <metal_stdlib>
using namespace metal;
struct MosaicVertex { float4 position [[position]]; float2 textureCoordinate; };
vertex MosaicVertex mosaic_vertex(uint vertexID [[vertex_id]]) {
    const float2 positions[3] = { float2(-1.0,-1.0), float2(3.0,-1.0), float2(-1.0,3.0) };
    const float2 coordinates[3] = { float2(0.0,1.0), float2(2.0,1.0), float2(0.0,-1.0) };
    MosaicVertex output;
    output.position = float4(positions[vertexID], 0.0, 1.0);
    output.textureCoordinate = coordinates[vertexID];
    return output;
}
fragment float4 mosaic_fragment(MosaicVertex input [[stage_in]],
                                texture2d<float> texture [[texture(0)]],
                                sampler samplerState [[sampler(0)]]) {
    return texture.sample(samplerState, input.textureCoordinate);
}
)MOSAIC_METAL";

@interface MosaicMetalSurfaceView ()
@property(nonatomic, strong) id<MTLDevice> device;
@property(nonatomic, strong) id<MTLCommandQueue> commandQueue;
@property(nonatomic, strong) id<MTLRenderPipelineState> pipelineState;
@property(nonatomic, strong) id<MTLSamplerState> samplerState;
@property(nonatomic, strong, nullable) id<MTLTexture> texture;
@property(nonatomic, assign) IOSurfaceRef surface;
@property(nonatomic, assign) CGSize guestSize;
@property(nonatomic, assign) BOOL presentationSuspended;
@property(nonatomic, assign) uint32_t deferredSurfaceID;
@property(nonatomic, assign) NSUInteger deferredWidth;
@property(nonatomic, assign) NSUInteger deferredHeight;
@property(nonatomic, assign) BOOL deferredPresentationScheduled;
@property(nonatomic, assign) BOOL renderSubmissionInFlight;
@property(nonatomic, assign) BOOL renderRequestedWhileInFlight;
@property(nonatomic, copy, nullable) void (^pendingSharedCompletion)(BOOL consumed);
@end

@implementation MosaicMetalSurfaceView

+ (Class)layerClass { return CAMetalLayer.class; }

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self == nil) return nil;
    self.opaque = YES;
    self.backgroundColor = UIColor.blackColor;
    self.device = MTLCreateSystemDefaultDevice();
    self.commandQueue = [self.device newCommandQueue];
    CAMetalLayer* metalLayer = (CAMetalLayer*)self.layer;
    metalLayer.device = self.device;
    metalLayer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    metalLayer.framebufferOnly = YES;
    metalLayer.opaque = YES;
    metalLayer.allowsNextDrawableTimeout = YES;

    NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
    [center addObserver:self selector:@selector(mosaic_suspendPresentation)
                   name:UIApplicationWillResignActiveNotification object:nil];
    [center addObserver:self selector:@selector(mosaic_suspendPresentation)
                   name:UIApplicationDidEnterBackgroundNotification object:nil];
    [center addObserver:self selector:@selector(mosaic_suspendPresentation)
                   name:UISceneWillDeactivateNotification object:nil];
    [center addObserver:self selector:@selector(mosaic_suspendPresentation)
                   name:UISceneDidEnterBackgroundNotification object:nil];
    [center addObserver:self selector:@selector(mosaic_resumePresentation)
                   name:UIApplicationDidBecomeActiveNotification object:nil];
    [center addObserver:self selector:@selector(mosaic_resumePresentation)
                   name:UISceneDidActivateNotification object:nil];

    NSError* error = nil;
    id<MTLLibrary> library = [self.device
        newLibraryWithSource:[NSString stringWithUTF8String:kMosaicMetalSurfaceShader]
                      options:nil error:&error];
    if (library != nil) {
        MTLRenderPipelineDescriptor* descriptor = [MTLRenderPipelineDescriptor new];
        descriptor.vertexFunction = [library newFunctionWithName:@"mosaic_vertex"];
        descriptor.fragmentFunction = [library newFunctionWithName:@"mosaic_fragment"];
        descriptor.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
        self.pipelineState = [self.device newRenderPipelineStateWithDescriptor:descriptor error:&error];
        MTLSamplerDescriptor* samplerDescriptor = [MTLSamplerDescriptor new];
        samplerDescriptor.minFilter = MTLSamplerMinMagFilterLinear;
        samplerDescriptor.magFilter = MTLSamplerMinMagFilterLinear;
        samplerDescriptor.sAddressMode = MTLSamplerAddressModeClampToEdge;
        samplerDescriptor.tAddressMode = MTLSamplerAddressModeClampToEdge;
        self.samplerState = [self.device newSamplerStateWithDescriptor:samplerDescriptor];
    }
    if (self.device == nil || self.commandQueue == nil || self.pipelineState == nil ||
        self.samplerState == nil) {
        NSLog(@"[MosaicMetal] host renderer unavailable: %@", error.localizedDescription);
    }
    return self;
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [self clearSurface];
}

- (void)mosaic_suspendPresentation { self.presentationSuspended = YES; }

- (void)mosaic_resumePresentation {
    self.presentationSuspended = NO;
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil || self.presentationSuspended) return;
        if (self.deferredSurfaceID != 0) {
            uint32_t surfaceID = self.deferredSurfaceID;
            NSUInteger width = self.deferredWidth;
            NSUInteger height = self.deferredHeight;
            self.deferredSurfaceID = 0;
            self.deferredWidth = 0;
            self.deferredHeight = 0;
            [self mosaic_bindAndPresentSurfaceID:surfaceID width:width height:height];
            return;
        }
        if (self.texture != nil) [self renderCurrentTexture];
    });
}

- (BOOL)mosaic_hostSceneIsActive {
    if (UIApplication.sharedApplication.applicationState != UIApplicationStateActive) return NO;
    UIWindowScene* scene = self.window.windowScene;
    if (scene == nil) {
        for (UIScene* candidate in UIApplication.sharedApplication.connectedScenes) {
            if (candidate.activationState == UISceneActivationStateForegroundActive) return YES;
        }
        return NO;
    }
    return scene.activationState == UISceneActivationStateForegroundActive;
}

- (BOOL)mosaic_canPresentDrawable {
    if (self.presentationSuspended || self.hidden || self.alpha < 0.01) return NO;
    if (self.window == nil || self.bounds.size.width < 1.0 || self.bounds.size.height < 1.0) return NO;
    return [self mosaic_hostSceneIsActive];
}

- (BOOL)mosaic_updateDrawableSize {
    CAMetalLayer* metalLayer = (CAMetalLayer*)self.layer;
    const CGFloat scale = MAX(1.0, self.window.screen.scale);
    self.contentScaleFactor = scale;
    metalLayer.contentsScale = scale;
    const CGFloat width = self.bounds.size.width * scale;
    const CGFloat height = self.bounds.size.height * scale;
    if (!(width >= 1.0 && height >= 1.0 && isfinite(width) && isfinite(height))) return NO;
    metalLayer.drawableSize = CGSizeMake(width, height);
    return metalLayer.drawableSize.width >= 1.0 && metalLayer.drawableSize.height >= 1.0;
}

- (void)layoutSubviews {
    [super layoutSubviews];
    (void)[self mosaic_updateDrawableSize];
    if (self.deferredSurfaceID != 0 && !self.deferredPresentationScheduled &&
        [self mosaic_canPresentDrawable]) {
        self.deferredPresentationScheduled = YES;
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) self = weakSelf;
            if (self == nil) return;
            self.deferredPresentationScheduled = NO;
            if (self.deferredSurfaceID == 0 || ![self mosaic_canPresentDrawable]) return;
            uint32_t surfaceID = self.deferredSurfaceID;
            NSUInteger width = self.deferredWidth;
            NSUInteger height = self.deferredHeight;
            self.deferredSurfaceID = 0;
            self.deferredWidth = 0;
            self.deferredHeight = 0;
            [self mosaic_bindAndPresentSurfaceID:surfaceID width:width height:height];
        });
    }
}

- (void)presentIOSurfaceWithID:(uint32_t)surfaceID
                         width:(NSUInteger)width
                        height:(NSUInteger)height {
    if (surfaceID == 0 || width == 0 || height == 0 || self.device == nil) return;
    if (![self mosaic_canPresentDrawable]) {
        self.deferredSurfaceID = surfaceID;
        self.deferredWidth = width;
        self.deferredHeight = height;
        return;
    }
    [self mosaic_bindAndPresentSurfaceID:surfaceID width:width height:height];
}

- (void)mosaic_bindAndPresentSurfaceID:(uint32_t)surfaceID
                                 width:(NSUInteger)width
                                height:(NSUInteger)height {
    if (surfaceID == 0 || width == 0 || height == 0 || self.device == nil) return;
    IOSurfaceRef surface = IOSurfaceLookup((IOSurfaceID)surfaceID);
    if (surface == NULL) {
        NSLog(@"[MosaicMetal] IOSurface lookup failed id=%u", surfaceID);
        return;
    }
    [self mosaic_bindSurfaceRef:surface width:width height:height];
    CFRelease(surface);
    [self renderCurrentTexture];
}

- (BOOL)mosaic_bindSurfaceRef:(IOSurfaceRef)surface
                        width:(NSUInteger)width
                       height:(NSUInteger)height {
    if (surface == NULL || width == 0 || height == 0 || self.device == nil ||
        IOSurfaceGetWidth(surface) < width || IOSurfaceGetHeight(surface) < height ||
        IOSurfaceGetBytesPerElement(surface) != 4 || IOSurfaceGetBytesPerRow(surface) < width * 4) {
        return NO;
    }
    MTLTextureDescriptor* descriptor = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                     width:width height:height mipmapped:NO];
    descriptor.storageMode = MTLStorageModeShared;
    descriptor.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> texture = [self.device newTextureWithDescriptor:descriptor
                                                            iosurface:surface plane:0];
    if (texture == nil) return NO;

    CFRetain(surface);
    [self clearSurface];
    self.surface = surface;
    self.texture = texture;
    self.guestSize = CGSizeMake(width, height);
    self.deferredSurfaceID = 0;
    self.deferredWidth = 0;
    self.deferredHeight = 0;
    return YES;
}

- (void)bindSharedIOSurface:(IOSurface*)surface
                      width:(NSUInteger)width
                     height:(NSUInteger)height {
    if (surface == nil) return;
    IOSurfaceRef surfaceRef = (__bridge IOSurfaceRef)surface;
    if (![self mosaic_bindSurfaceRef:surfaceRef width:width height:height]) {
        NSLog(@"[MosaicMetal] rejected shared IOSurface size=%lux%lu",
              (unsigned long)width, (unsigned long)height);
    }
}

- (void)presentCurrentSurface { [self renderCurrentTexture]; }

- (void)presentCurrentSurfaceWithCompletion:(void (^)(BOOL consumed))completion {
    if (completion == nil) {
        [self presentCurrentSurface];
        return;
    }
    if (self.pendingSharedCompletion != nil || self.texture == nil || self.commandQueue == nil ||
        self.pipelineState == nil || ![self mosaic_canPresentDrawable] ||
        ![self mosaic_updateDrawableSize]) {
        completion(NO);
        return;
    }
    self.pendingSharedCompletion = [completion copy];
    [self renderCurrentTexture];
}

- (void)presentBGRABytes:(const void*)bytes
                   width:(NSUInteger)width
                  height:(NSUInteger)height
             bytesPerRow:(NSUInteger)bytesPerRow {
    if (bytes == NULL || width == 0 || height == 0 || bytesPerRow < width * 4 ||
        self.device == nil) return;
    id<MTLTexture> texture = self.texture;
    if (texture == nil || texture.width != width || texture.height != height || self.surface != NULL) {
        MTLTextureDescriptor* descriptor = [MTLTextureDescriptor
            texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                         width:width height:height mipmapped:NO];
        descriptor.storageMode = MTLStorageModeShared;
        descriptor.usage = MTLTextureUsageShaderRead;
        texture = [self.device newTextureWithDescriptor:descriptor];
        if (texture == nil) return;
        [self clearSurface];
        self.texture = texture;
        self.guestSize = CGSizeMake(width, height);
    }
    [texture replaceRegion:MTLRegionMake2D(0, 0, width, height)
               mipmapLevel:0
                 withBytes:bytes
               bytesPerRow:bytesPerRow];
    [self renderCurrentTexture];
}

- (void)clearSurface {
    self.texture = nil;
    if (self.surface != NULL) {
        CFRelease(self.surface);
        self.surface = NULL;
    }
    self.guestSize = CGSizeZero;
}

- (nullable UIImage*)snapshotCurrentSurface {
    IOSurfaceRef surface = self.surface;
    if (surface == NULL) return nil;
    CFRetain(surface);
    if (IOSurfaceLock(surface, kIOSurfaceLockReadOnly | kIOSurfaceLockAvoidSync, NULL) != 0) {
        CFRelease(surface);
        return nil;
    }

    const size_t width = IOSurfaceGetWidth(surface);
    const size_t height = IOSurfaceGetHeight(surface);
    const size_t bytesPerRow = IOSurfaceGetBytesPerRow(surface);
    const void* baseAddress = IOSurfaceGetBaseAddress(surface);
    UIImage* result = nil;
    const size_t sizeMax = (size_t)-1;
    if (width > 0 && height > 0 && width <= sizeMax / 4 &&
        bytesPerRow >= width * 4 && bytesPerRow <= sizeMax / height && baseAddress != NULL) {
        const size_t byteCount = bytesPerRow * height;
        CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, baseAddress, byteCount, NULL);
        CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
        CGBitmapInfo bitmapInfo = kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst;
        CGImageRef source = provider != NULL && colorSpace != NULL
            ? CGImageCreate(width, height, 8, 32, bytesPerRow, colorSpace,
                            bitmapInfo, provider, NULL, false, kCGRenderingIntentDefault)
            : NULL;
        if (source != NULL) {
            const CGFloat scale = MIN(1.0, 720.0 / (CGFloat)width);
            const CGSize target = CGSizeMake(MAX(1.0, floor((CGFloat)width * scale)),
                                              MAX(1.0, floor((CGFloat)height * scale)));
            UIGraphicsImageRendererFormat* format = [UIGraphicsImageRendererFormat defaultFormat];
            format.scale = 1.0;
            UIGraphicsImageRenderer* renderer = [[UIGraphicsImageRenderer alloc]
                initWithSize:target format:format];
            UIImage* sourceImage = [UIImage imageWithCGImage:source scale:1.0 orientation:UIImageOrientationUp];
            result = [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
                CGContextSetInterpolationQuality(context.CGContext, kCGInterpolationMedium);
                [sourceImage drawInRect:CGRectMake(0.0, 0.0, target.width, target.height)];
            }];
            CGImageRelease(source);
        }
        if (colorSpace != NULL) CGColorSpaceRelease(colorSpace);
        if (provider != NULL) CGDataProviderRelease(provider);
    }
    IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, NULL);
    CFRelease(surface);
    return result;
}

- (void)mosaic_failPendingSharedCompletion {
    void (^completion)(BOOL) = self.pendingSharedCompletion;
    self.pendingSharedCompletion = nil;
    if (completion != nil) completion(NO);
}

- (void)renderCurrentTexture {
    if (self.texture == nil || self.commandQueue == nil || self.pipelineState == nil ||
        ![self mosaic_canPresentDrawable] || ![self mosaic_updateDrawableSize]) {
        [self mosaic_failPendingSharedCompletion];
        return;
    }
    if (self.renderSubmissionInFlight) {
        self.renderRequestedWhileInFlight = YES;
        return;
    }

    CAMetalLayer* metalLayer = (CAMetalLayer*)self.layer;
    id<CAMetalDrawable> drawable = [metalLayer nextDrawable];
    if (drawable == nil) {
        [self mosaic_failPendingSharedCompletion];
        return;
    }

    MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = drawable.texture;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 1.0);

    id<MTLCommandBuffer> commandBuffer = [self.commandQueue commandBuffer];
    if (commandBuffer == nil) {
        [self mosaic_failPendingSharedCompletion];
        return;
    }
    id<MTLRenderCommandEncoder> encoder = [commandBuffer renderCommandEncoderWithDescriptor:pass];
    if (encoder == nil) {
        [self mosaic_failPendingSharedCompletion];
        return;
    }
    [encoder setRenderPipelineState:self.pipelineState];
    [encoder setFragmentTexture:self.texture atIndex:0];
    [encoder setFragmentSamplerState:self.samplerState atIndex:0];

    mosaic::runtime::InputRect viewport = {
        0.0, 0.0, (double)drawable.texture.width, (double)drawable.texture.height
    };
    if (!self.scaleToFill) {
        viewport = mosaic::runtime::aspectFitInputRect(
            {(double)drawable.texture.width, (double)drawable.texture.height},
            {(double)self.guestSize.width, (double)self.guestSize.height});
    }
    if (viewport.width > 0.0 && viewport.height > 0.0) {
        MTLViewport metalViewport = {
            viewport.x, viewport.y, viewport.width, viewport.height, 0.0, 1.0
        };
        [encoder setViewport:metalViewport];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    }
    [encoder endEncoding];
    [commandBuffer presentDrawable:drawable];
    self.renderSubmissionInFlight = YES;

    __weak __typeof__(self) weakSelf = self;
    [commandBuffer addCompletedHandler:^(id<MTLCommandBuffer> completed) {
        const BOOL consumed = completed.status == MTLCommandBufferStatusCompleted;
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) self = weakSelf;
            if (self == nil) return;
            self.renderSubmissionInFlight = NO;
            if (self.renderRequestedWhileInFlight) {
                self.renderRequestedWhileInFlight = NO;
                [self renderCurrentTexture];
                return;
            }
            void (^completion)(BOOL) = self.pendingSharedCompletion;
            self.pendingSharedCompletion = nil;
            if (completion != nil) completion(consumed);
        });
    }];
    [commandBuffer commit];
}

@end
