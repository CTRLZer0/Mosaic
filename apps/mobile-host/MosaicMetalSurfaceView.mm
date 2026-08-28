/*
 * Mosaic — Metal guest surface view
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: presents IOSurface-backed guest frames with the host Metal layer.
 * Changelog:
 * - 2026-08-29 — use the unified aspect-fit viewport shared with guest input mapping.
 * - 2026-08-29 — harden bounded IOSurface preview scaling and overflow checks.
 * - 2026-08-29 — downscale switcher snapshots without first duplicating the full IOSurface.
 * - 2026-08-28 — add the native guest surface presentation view.
 */

#import "MosaicMetalSurfaceView.h"

#import <IOSurface/IOSurfaceRef.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include <math.h>
#include <mosaic/runtime/InputGeometry.h>

static const char kMosaicMetalSurfaceShader[] = R"MOSAIC_METAL(
#include <metal_stdlib>
using namespace metal;

struct MosaicVertex {
    float4 position [[position]];
    float2 textureCoordinate;
};

vertex MosaicVertex mosaic_vertex(uint vertexID [[vertex_id]]) {
    const float2 positions[3] = {
        float2(-1.0, -1.0),
        float2( 3.0, -1.0),
        float2(-1.0,  3.0),
    };
    const float2 coordinates[3] = {
        float2(0.0, 1.0),
        float2(2.0, 1.0),
        float2(0.0, -1.0),
    };
    MosaicVertex output;
    output.position = float4(positions[vertexID], 0.0, 1.0);
    output.textureCoordinate = coordinates[vertexID];
    return output;
}

fragment float4 mosaic_fragment(
    MosaicVertex input [[stage_in]],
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

- (void)dealloc { [self clearSurface]; }

- (void)layoutSubviews {
    [super layoutSubviews];
    CAMetalLayer* metalLayer = (CAMetalLayer*)self.layer;
    metalLayer.drawableSize = CGSizeMake(self.bounds.size.width * self.contentScaleFactor,
                                         self.bounds.size.height * self.contentScaleFactor);
    if (self.texture != nil) [self renderCurrentTexture];
}

- (void)presentIOSurfaceWithID:(uint32_t)surfaceID
                         width:(NSUInteger)width
                        height:(NSUInteger)height {
    if (surfaceID == 0 || width == 0 || height == 0 || self.device == nil) return;
    IOSurfaceRef surface = IOSurfaceLookup((IOSurfaceID)surfaceID);
    if (surface == NULL) {
        NSLog(@"[MosaicMetal] IOSurface lookup failed id=%u", surfaceID);
        return;
    }
    MTLTextureDescriptor* descriptor = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                     width:width height:height mipmapped:NO];
    descriptor.storageMode = MTLStorageModeShared;
    descriptor.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> texture = [self.device newTextureWithDescriptor:descriptor
                                                            iosurface:surface plane:0];
    if (texture == nil) {
        CFRelease(surface);
        NSLog(@"[MosaicMetal] texture creation failed id=%u size=%lux%lu",
              surfaceID, (unsigned long)width, (unsigned long)height);
        return;
    }
    [self clearSurface];
    self.surface = surface;
    self.texture = texture;
    self.guestSize = CGSizeMake(width, height);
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
    if (IOSurfaceLock(surface, kIOSurfaceLockReadOnly, NULL) != 0) {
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
            UIImage* sourceImage = [UIImage imageWithCGImage:source
                                                       scale:1.0
                                                 orientation:UIImageOrientationUp];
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

- (void)renderCurrentTexture {
    if (self.texture == nil || self.commandQueue == nil || self.pipelineState == nil) return;
    CAMetalLayer* metalLayer = (CAMetalLayer*)self.layer;
    id<CAMetalDrawable> drawable = [metalLayer nextDrawable];
    if (drawable == nil) return;

    MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = drawable.texture;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 1.0);

    id<MTLCommandBuffer> commandBuffer = [self.commandQueue commandBuffer];
    id<MTLRenderCommandEncoder> encoder = [commandBuffer renderCommandEncoderWithDescriptor:pass];
    [encoder setRenderPipelineState:self.pipelineState];
    [encoder setFragmentTexture:self.texture atIndex:0];
    [encoder setFragmentSamplerState:self.samplerState atIndex:0];

    const mosaic::runtime::InputRect viewport = mosaic::runtime::aspectFitInputRect(
        {(double)drawable.texture.width, (double)drawable.texture.height},
        {(double)self.guestSize.width, (double)self.guestSize.height});
    if (viewport.width > 0.0 && viewport.height > 0.0) {
        MTLViewport metalViewport;
        metalViewport.originX = viewport.x;
        metalViewport.originY = viewport.y;
        metalViewport.width = viewport.width;
        metalViewport.height = viewport.height;
        metalViewport.znear = 0.0;
        metalViewport.zfar = 1.0;
        [encoder setViewport:metalViewport];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    }
    [encoder endEncoding];
    [commandBuffer presentDrawable:drawable];
    [commandBuffer commit];
}

@end