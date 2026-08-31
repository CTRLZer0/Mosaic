/*
 * Mosaic — isolated runner GPU capability bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: anonymous per-runner XPC endpoint used to transfer non-global
 *         IOSurface capabilities and lightweight frame generations to the host.
 */
#pragma once

#import <Foundation/Foundation.h>

@class IOSurface;
@class NSXPCListenerEndpoint;

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MOSAICRunnerGPUSharedSurfaceBoundNotification;
FOUNDATION_EXPORT NSNotificationName const MOSAICRunnerGPUSharedSurfacePresentedNotification;
FOUNDATION_EXPORT NSString* const MOSAICRunnerGPUWindowIDKey;
FOUNDATION_EXPORT NSString* const MOSAICRunnerGPUSurfaceKey;
FOUNDATION_EXPORT NSString* const MOSAICRunnerGPUWidthKey;
FOUNDATION_EXPORT NSString* const MOSAICRunnerGPUHeightKey;
FOUNDATION_EXPORT NSString* const MOSAICRunnerGPUGenerationKey;

@protocol MosaicGuestGPUTransportXPC
- (void)bindIOSurface:(IOSurface*)surface
             windowID:(uint64_t)windowID
                width:(uint32_t)width
               height:(uint32_t)height;
- (void)presentWindowID:(uint64_t)windowID generation:(uint32_t)generation;
@end

@interface MosaicRunnerGPUBridge : NSObject

@property(nonatomic, readonly) NSXPCListenerEndpoint* endpoint;

/// Creates and immediately activates an anonymous one-connection listener.
/// The returned endpoint is safe to place in the generation-bound extension
/// request. No Mach service name or global IOSurface namespace is involved.
+ (nullable instancetype)activeBridge;

- (void)invalidate;

@end

NS_ASSUME_NONNULL_END
