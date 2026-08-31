/*
 * Mosaic — isolated runner GPU capability bridge implementation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: accepts one anonymous XPC connection from the active runner and
 *         forwards validated indexed IOSurface capabilities/generations to the
 *         shared guest compositor. Surface indexing remains a transport detail;
 *         present replies are completed by the host Metal consumer.
 * Changelog:
 * - 2026-09-01: clear active compositor capabilities on bridge/XPC invalidation.
 * - 2026-09-01: release indexed capabilities eagerly and clear active bindings.
 */
#import "MosaicRunnerGPUBridge.h"

#import <IOSurface/IOSurface.h>

NSNotificationName const MOSAICRunnerGPUSharedSurfaceBoundNotification =
    @"MOSAICRunnerGPUSharedSurfaceBoundNotification";
NSNotificationName const MOSAICRunnerGPUSharedSurfaceUnboundNotification =
    @"MOSAICRunnerGPUSharedSurfaceUnboundNotification";
NSNotificationName const MOSAICRunnerGPUSharedSurfacePresentedNotification =
    @"MOSAICRunnerGPUSharedSurfacePresentedNotification";
NSString* const MOSAICRunnerGPUWindowIDKey = @"windowID";
NSString* const MOSAICRunnerGPUSurfaceIndexKey = @"surfaceIndex";
NSString* const MOSAICRunnerGPUSurfaceKey = @"surface";
NSString* const MOSAICRunnerGPUWidthKey = @"width";
NSString* const MOSAICRunnerGPUHeightKey = @"height";
NSString* const MOSAICRunnerGPUGenerationKey = @"generation";
NSString* const MOSAICRunnerGPUCompletionKey = @"completion";

static const uint32_t kMOSAICRunnerGPUMaximumExtent = 8192u;
static const uint32_t kMOSAICRunnerGPUMaximumSurfaceIndex = 7u;
static const OSType kMOSAICRunnerGPUBGRA = 'BGRA';

@interface MosaicRunnerGPUBridge () <NSXPCListenerDelegate, MosaicGuestGPUTransportXPC>
@property(nonatomic, strong) NSXPCListener* listener;
@property(nonatomic, strong, nullable) NSXPCConnection* connection;
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, NSMutableDictionary<NSNumber*, IOSurface*>*>* boundSurfaces;
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, NSNumber*>* activeSurfaceIndexes;
@property(nonatomic, assign) BOOL invalidated;
@end

@implementation MosaicRunnerGPUBridge

+ (nullable instancetype)activeBridge {
    MosaicRunnerGPUBridge* bridge = [[self alloc] init];
    if (bridge == nil) return nil;
    bridge.listener = NSXPCListener.anonymousListener;
    bridge.boundSurfaces = [NSMutableDictionary dictionary];
    bridge.activeSurfaceIndexes = [NSMutableDictionary dictionary];
    bridge.listener.delegate = bridge;
    [bridge.listener resume];
    return bridge;
}

- (NSXPCListenerEndpoint*)endpoint { return self.listener.endpoint; }

- (void)postUnboundWindowID:(uint64_t)windowID
               surfaceIndex:(uint32_t)surfaceIndex {
    NSDictionary* info = @{
        MOSAICRunnerGPUWindowIDKey: @(windowID),
        MOSAICRunnerGPUSurfaceIndexKey: @(surfaceIndex),
    };
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSNotificationCenter.defaultCenter
            postNotificationName:MOSAICRunnerGPUSharedSurfaceUnboundNotification
                          object:self
                        userInfo:info];
    });
}

- (void)postUnboundActiveSnapshot:(NSDictionary<NSNumber*, NSNumber*>*)active {
    for (NSNumber* windowKey in active) {
        NSNumber* index = active[windowKey];
        if (windowKey.unsignedLongLongValue == 0 || index == nil ||
            index.unsignedIntValue > kMOSAICRunnerGPUMaximumSurfaceIndex) {
            continue;
        }
        [self postUnboundWindowID:windowKey.unsignedLongLongValue
                     surfaceIndex:index.unsignedIntValue];
    }
}

- (void)invalidate {
    NSXPCConnection* connection = nil;
    NSDictionary<NSNumber*, NSNumber*>* active = nil;
    @synchronized (self) {
        if (self.invalidated) return;
        self.invalidated = YES;
        connection = self.connection;
        self.connection = nil;
        active = [self.activeSurfaceIndexes copy];
        [self.boundSurfaces removeAllObjects];
        [self.activeSurfaceIndexes removeAllObjects];
    }
    [self postUnboundActiveSnapshot:active];
    [connection invalidate];
    [self.listener invalidate];
}

- (void)dealloc { [self invalidate]; }

- (BOOL)listener:(NSXPCListener*)listener
shouldAcceptNewConnection:(NSXPCConnection*)newConnection {
    (void)listener;
    @synchronized (self) {
        if (self.invalidated || self.connection != nil) return NO;

        NSXPCInterface* interface = [NSXPCInterface
            interfaceWithProtocol:@protocol(MosaicGuestGPUTransportXPC)];
        [interface setClasses:[NSSet setWithObject:IOSurface.class]
                  forSelector:@selector(bindIOSurface:windowID:surfaceIndex:width:height:)
                argumentIndex:0
                      ofReply:NO];
        newConnection.exportedInterface = interface;
        newConnection.exportedObject = self;
        __weak __typeof__(self) weakSelf = self;
        newConnection.invalidationHandler = ^{
            __strong __typeof__(weakSelf) self = weakSelf;
            if (self == nil) return;
            NSDictionary<NSNumber*, NSNumber*>* active = nil;
            @synchronized (self) {
                if (self.connection == newConnection) self.connection = nil;
                active = [self.activeSurfaceIndexes copy];
                [self.boundSurfaces removeAllObjects];
                [self.activeSurfaceIndexes removeAllObjects];
            }
            [self postUnboundActiveSnapshot:active];
        };
        newConnection.interruptionHandler = ^{};
        self.connection = newConnection;
    }
    [newConnection resume];
    return YES;
}

- (NSDictionary*)notificationInfoForSurface:(IOSurface*)surface
                                   windowID:(uint64_t)windowID
                               surfaceIndex:(uint32_t)surfaceIndex {
    return @{
        MOSAICRunnerGPUWindowIDKey: @(windowID),
        MOSAICRunnerGPUSurfaceIndexKey: @(surfaceIndex),
        MOSAICRunnerGPUSurfaceKey: surface,
        MOSAICRunnerGPUWidthKey: @(surface.width),
        MOSAICRunnerGPUHeightKey: @(surface.height),
    };
}

- (void)postBoundSurface:(IOSurface*)surface
                windowID:(uint64_t)windowID
            surfaceIndex:(uint32_t)surfaceIndex {
    NSDictionary* info = [self notificationInfoForSurface:surface
                                                  windowID:windowID
                                              surfaceIndex:surfaceIndex];
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSNotificationCenter.defaultCenter
            postNotificationName:MOSAICRunnerGPUSharedSurfaceBoundNotification
                          object:self
                        userInfo:info];
    });
}

- (void)bindIOSurface:(IOSurface*)surface
             windowID:(uint64_t)windowID
         surfaceIndex:(uint32_t)surfaceIndex
                width:(uint32_t)width
               height:(uint32_t)height {
    if (surface == nil || windowID == 0 || surfaceIndex > kMOSAICRunnerGPUMaximumSurfaceIndex ||
        width == 0 || height == 0 || width > kMOSAICRunnerGPUMaximumExtent ||
        height > kMOSAICRunnerGPUMaximumExtent || surface.width < width ||
        surface.height < height || surface.bytesPerElement != 4 ||
        surface.bytesPerRow < (size_t)width * 4u || surface.pixelFormat != kMOSAICRunnerGPUBGRA) {
        return;
    }

    BOOL shouldPrimeCompositor = NO;
    @synchronized (self) {
        if (self.invalidated || self.connection == nil) return;
        NSNumber* windowKey = @(windowID);
        NSMutableDictionary<NSNumber*, IOSurface*>* windowSurfaces = self.boundSurfaces[windowKey];
        if (windowSurfaces == nil) {
            windowSurfaces = [NSMutableDictionary dictionaryWithCapacity:8];
            self.boundSurfaces[windowKey] = windowSurfaces;
        }
        windowSurfaces[@(surfaceIndex)] = surface;
        if (surfaceIndex == 0 && self.activeSurfaceIndexes[windowKey] == nil) {
            self.activeSurfaceIndexes[windowKey] = @0;
            shouldPrimeCompositor = YES;
        }
    }

    if (shouldPrimeCompositor) {
        [self postBoundSurface:surface windowID:windowID surfaceIndex:surfaceIndex];
    }
}

- (void)unbindWindowID:(uint64_t)windowID
          surfaceIndex:(uint32_t)surfaceIndex {
    if (windowID == 0 || surfaceIndex > kMOSAICRunnerGPUMaximumSurfaceIndex) return;

    BOOL wasActive = NO;
    @synchronized (self) {
        if (self.invalidated || self.connection == nil) return;
        NSNumber* windowKey = @(windowID);
        NSMutableDictionary<NSNumber*, IOSurface*>* windowSurfaces = self.boundSurfaces[windowKey];
        if (windowSurfaces[@(surfaceIndex)] == nil) return;
        [windowSurfaces removeObjectForKey:@(surfaceIndex)];
        if (windowSurfaces.count == 0) [self.boundSurfaces removeObjectForKey:windowKey];

        NSNumber* active = self.activeSurfaceIndexes[windowKey];
        wasActive = active != nil && active.unsignedIntValue == surfaceIndex;
        if (wasActive) [self.activeSurfaceIndexes removeObjectForKey:windowKey];
    }

    if (wasActive) [self postUnboundWindowID:windowID surfaceIndex:surfaceIndex];
}

- (void)presentWindowID:(uint64_t)windowID
           surfaceIndex:(uint32_t)surfaceIndex
             generation:(uint32_t)generation
              withReply:(void (^)(BOOL consumed))reply {
    if (windowID == 0 || surfaceIndex > kMOSAICRunnerGPUMaximumSurfaceIndex || generation == 0) {
        if (reply != nil) reply(NO);
        return;
    }

    IOSurface* surface = nil;
    BOOL changedSurface = NO;
    @synchronized (self) {
        NSNumber* windowKey = @(windowID);
        NSDictionary<NSNumber*, IOSurface*>* windowSurfaces = self.boundSurfaces[windowKey];
        if (self.invalidated || self.connection == nil) {
            if (reply != nil) reply(NO);
            return;
        }
        surface = windowSurfaces[@(surfaceIndex)];
        if (surface == nil) {
            if (reply != nil) reply(NO);
            return;
        }
        NSNumber* previous = self.activeSurfaceIndexes[windowKey];
        changedSurface = previous == nil || previous.unsignedIntValue != surfaceIndex;
        self.activeSurfaceIndexes[windowKey] = @(surfaceIndex);
    }

    if (changedSurface) {
        [self postBoundSurface:surface windowID:windowID surfaceIndex:surfaceIndex];
    }

    NSMutableDictionary* info = [[self notificationInfoForSurface:surface
                                                          windowID:windowID
                                                      surfaceIndex:surfaceIndex] mutableCopy];
    info[MOSAICRunnerGPUGenerationKey] = @(generation);
    if (reply != nil) {
        MOSAICRunnerGPUFrameCompletion completion = ^(BOOL consumed) { reply(consumed); };
        info[MOSAICRunnerGPUCompletionKey] = [completion copy];
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSNotificationCenter.defaultCenter
            postNotificationName:MOSAICRunnerGPUSharedSurfacePresentedNotification
                          object:self
                        userInfo:info];
    });
}

@end
