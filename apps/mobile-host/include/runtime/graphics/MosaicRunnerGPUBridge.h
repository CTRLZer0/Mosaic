/*
 * Mosaic — isolated runner GPU capability bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: anonymous per-runner XPC endpoint used to transfer non-global
 *         IOSurface capabilities and indexed frame generations. Present replies
 *         are completed only after the host Metal command buffer consumed the
 *         selected IOSurface, preventing producer/consumer reuse races.
 * Changelog:
 * - 2026-09-01: add explicit indexed capability release notifications.
 */
#pragma once

#import <Foundation/Foundation.h>

@class IOSurface;
@class NSXPCListenerEndpoint;

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MOSAICRunnerGPUSharedSurfaceBoundNotification;
FOUNDATION_EXPORT NSNotificationName const MOSAICRunnerGPUSharedSurfaceUnboundNotification;
FOUNDATION_EXPORT NSNotificationName const MOSAICRunnerGPUSharedSurfacePresentedNotification;
FOUNDATION_EXPORT NSString* const MOSAICRunnerGPUWindowIDKey;
FOUNDATION_EXPORT NSString* const MOSAICRunnerGPUSurfaceIndexKey;
FOUNDATION_EXPORT NSString* const MOSAICRunnerGPUSurfaceKey;
FOUNDATION_EXPORT NSString* const MOSAICRunnerGPUWidthKey;
FOUNDATION_EXPORT NSString* const MOSAICRunnerGPUHeightKey;
FOUNDATION_EXPORT NSString* const MOSAICRunnerGPUGenerationKey;
FOUNDATION_EXPORT NSString* const MOSAICRunnerGPUCompletionKey;

typedef void (^MOSAICRunnerGPUFrameCompletion)(BOOL consumed);

@protocol MosaicGuestGPUTransportXPC
- (void)bindIOSurface:(IOSurface*)surface
             windowID:(uint64_t)windowID
         surfaceIndex:(uint32_t)surfaceIndex
                width:(uint32_t)width
               height:(uint32_t)height;
- (void)unbindWindowID:(uint64_t)windowID
          surfaceIndex:(uint32_t)surfaceIndex;
- (void)presentWindowID:(uint64_t)windowID
           surfaceIndex:(uint32_t)surfaceIndex
             generation:(uint32_t)generation
              withReply:(void (^)(BOOL consumed))reply;
@end

@interface MosaicRunnerGPUBridge : NSObject
@property(nonatomic, readonly) NSXPCListenerEndpoint* endpoint;
+ (nullable instancetype)activeBridge;
- (void)invalidate;
@end

NS_ASSUME_NONNULL_END
