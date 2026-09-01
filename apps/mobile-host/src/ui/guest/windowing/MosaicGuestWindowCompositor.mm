/*
 * Mosaic — reusable WindowServer-backed guest compositor.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: runtime-neutral guest-window presentation shared by Qt, Android and
 *         future runtimes. WindowServer is the sole authority for geometry,
 *         focus, visibility and z-order. Pixels arrive through the proven
 *         SurfaceSlot CPU fallback or capability-scoped IOSurface GPU path and
 *         terminate in the existing MosaicMetalSurfaceView presenter.
 * Changelog:
 * - 2026-09-01: converge on main's FreeCAD-validated WindowServer and 30 FPS SurfaceSlot path.
 * - 2026-09-01: retain capability-scoped zero-copy IOSurface bind/present/unbind.
 * - 2026-08-31: extract toolkit-neutral guest presentation from Qt.
 */
#import "MosaicGuestWindowCompositor.h"

#import "MosaicMetalSurfaceView.h"
#import "MosaicRunnerGPUBridge.h"

#include <mosaic/core/SurfaceSlot.h>
#include <mosaic/windowserver/WindowServer.h>

#import <IOSurface/IOSurface.h>
#import <QuartzCore/QuartzCore.h>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

NS_ASSUME_NONNULL_BEGIN

static const uint32_t kMosaicMaximumSharedSurfaceIndex = 7u;

@class MosaicGuestWindowCompositor;

@interface MosaicGuestSurfaceTickProxy : NSObject
@property(nonatomic, weak) MosaicGuestWindowCompositor* compositor;
- (void)tick:(CADisplayLink*)link;
@end

@interface MosaicGuestWindowSurfaceRecord : NSObject
@property(nonatomic, strong, nullable) MosaicMetalSurfaceView* surfaceView;
@property(nonatomic, copy, nullable) NSString* slotPath;
@property(nonatomic, assign) const void* slotBytes;
@property(nonatomic, assign) size_t slotLength;
@property(nonatomic, assign) int slotFd;
@property(nonatomic, assign) uint64_t guestKey;
@property(nonatomic, assign) mosaic::windowserver::WindowID serverID;
@property(nonatomic, assign) NSInteger guestZ;
@property(nonatomic, assign) BOOL visible;
@property(nonatomic, assign) uint32_t lastGeneration;
@property(nonatomic, assign) uint32_t lastSharedGeneration;
@property(nonatomic, assign) uint32_t activeSharedSurfaceIndex;
@property(nonatomic, assign) BOOL usesSharedSurface;
- (void)unmapSlot;
@end

@implementation MosaicGuestWindowSurfaceRecord
- (instancetype)init {
    self = [super init];
    if (self != nil) _slotFd = -1;
    return self;
}
- (void)unmapSlot {
    if (_slotBytes != NULL && _slotLength > 0) munmap((void*)_slotBytes, _slotLength);
    if (_slotFd >= 0) close(_slotFd);
    _slotBytes = NULL;
    _slotLength = 0;
    _slotFd = -1;
    _slotPath = nil;
    _lastGeneration = 0;
}
- (void)dealloc { [self unmapSlot]; }
@end

@interface MosaicGuestWindowCompositorState : NSObject {
@public
    mosaic::windowserver::WindowServer server;
}
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, MosaicGuestWindowSurfaceRecord*>* byGuestKey;
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, MosaicGuestWindowSurfaceRecord*>* byServerID;
@end

@implementation MosaicGuestWindowCompositorState
- (instancetype)init {
    self = [super init];
    if (self != nil) {
        _byGuestKey = [NSMutableDictionary dictionary];
        _byServerID = [NSMutableDictionary dictionary];
    }
    return self;
}
@end

@interface MosaicGuestWindowCompositor ()
@property(nonatomic, weak) UIView* canvasView;
@property(nonatomic, weak) UIView* inputOverlayView;
@property(nonatomic, strong) MosaicGuestWindowCompositorState* state;
@property(nonatomic, readwrite) CGSize logicalScreenSize;
@property(nonatomic, strong, nullable) CADisplayLink* displayLink;
@property(nonatomic, strong, nullable) MosaicGuestSurfaceTickProxy* tickProxy;
- (void)tickSurfaceSlots:(nullable CADisplayLink*)link;
@end

@implementation MosaicGuestSurfaceTickProxy
- (void)tick:(CADisplayLink*)link { [self.compositor tickSurfaceSlots:link]; }
@end

@implementation MosaicGuestWindowCompositor

- (instancetype)initWithCanvasView:(UIView*)canvasView
                  inputOverlayView:(UIView*)inputOverlayView {
    self = [super init];
    if (self != nil) {
        _canvasView = canvasView;
        _inputOverlayView = inputOverlayView;
        _state = [[MosaicGuestWindowCompositorState alloc] init];
        NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
        [center addObserver:self selector:@selector(sharedSurfaceBound:)
                       name:MOSAICRunnerGPUSharedSurfaceBoundNotification object:nil];
        [center addObserver:self selector:@selector(sharedSurfaceUnbound:)
                       name:MOSAICRunnerGPUSharedSurfaceUnboundNotification object:nil];
        [center addObserver:self selector:@selector(sharedSurfacePresented:)
                       name:MOSAICRunnerGPUSharedSurfacePresentedNotification object:nil];
    }
    return self;
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [self.displayLink invalidate];
}

- (BOOL)hasWindows { return self.state.byGuestKey.count > 0; }

- (MosaicMetalSurfaceView*)ensureSurfaceViewForRecord:(MosaicGuestWindowSurfaceRecord*)record {
    if (record.surfaceView != nil) return record.surfaceView;
    UIView* canvas = self.canvasView;
    if (canvas == nil) return nil;
    MosaicMetalSurfaceView* view = [[MosaicMetalSurfaceView alloc] initWithFrame:CGRectZero];
    view.scaleToFill = YES;
    view.userInteractionEnabled = NO;
    view.autoresizingMask = UIViewAutoresizingNone;
    [canvas addSubview:view];
    record.surfaceView = view;
    return view;
}

- (CGRect)hostFrameForWindow:(const mosaic::windowserver::WindowState&)window {
    const CGSize screen = self.logicalScreenSize;
    const CGSize bounds = self.canvasView.bounds.size;
    if (screen.width <= 0.0 || screen.height <= 0.0 || bounds.width <= 0.0 || bounds.height <= 0.0) {
        return CGRectZero;
    }
    const CGRect frame = CGRectMake(window.frame.x, window.frame.y,
                                    window.frame.width, window.frame.height);
    const BOOL coversScreen = frame.origin.x <= 1.0 && frame.origin.y <= 1.0 &&
        frame.size.width >= screen.width - 2.0 && frame.size.height >= screen.height - 2.0;
    if (coversScreen) return CGRectMake(0.0, 0.0, bounds.width, bounds.height);
    const CGFloat scale = MIN(bounds.width / screen.width, bounds.height / screen.height);
    const CGSize fitted = CGSizeMake(screen.width * scale, screen.height * scale);
    const CGPoint origin = CGPointMake((bounds.width - fitted.width) * 0.5,
                                       (bounds.height - fitted.height) * 0.5);
    return CGRectMake(origin.x + frame.origin.x * scale,
                      origin.y + frame.origin.y * scale,
                      MAX(1.0, frame.size.width * scale),
                      MAX(1.0, frame.size.height * scale));
}

- (void)focusTopVisibleWindow {
    NSInteger topZ = NSIntegerMin;
    mosaic::windowserver::WindowID topID = 0;
    for (MosaicGuestWindowSurfaceRecord* candidate in self.state.byGuestKey.allValues) {
        if (!candidate.visible) continue;
        if (topID == 0 || candidate.guestZ >= topZ) {
            topZ = candidate.guestZ;
            topID = candidate.serverID;
        }
    }
    const auto focused = self.state->server.focusedWindow();
    if (topID != 0 && (!focused.has_value() || *focused != topID)) {
        (void)self.state->server.focusWindow(topID);
    }
}

- (void)presentSurfaceWithID:(uint32_t)surfaceID
                       width:(NSUInteger)surfaceWidth
                      height:(NSUInteger)surfaceHeight
                    windowID:(uint64_t)windowID
                logicalFrame:(CGRect)logicalFrame
                      zOrder:(NSInteger)zOrder
                     visible:(BOOL)visible
                       alive:(BOOL)alive
           logicalScreenSize:(CGSize)logicalScreenSize {
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{
            [weakSelf presentSurfaceWithID:surfaceID width:surfaceWidth height:surfaceHeight
                                  windowID:windowID logicalFrame:logicalFrame zOrder:zOrder
                                   visible:visible alive:alive logicalScreenSize:logicalScreenSize];
        });
        return;
    }
    if (windowID == 0 || logicalScreenSize.width <= 0.0 || logicalScreenSize.height <= 0.0) return;

    self.logicalScreenSize = logicalScreenSize;
    NSNumber* guestKey = @(windowID);
    MosaicGuestWindowSurfaceRecord* record = self.state.byGuestKey[guestKey];
    if (!alive) {
        if (record != nil) {
            self.state->server.destroyWindow(record.serverID);
            [record unmapSlot];
            [record.surfaceView clearSurface];
            [record.surfaceView removeFromSuperview];
            [self.state.byServerID removeObjectForKey:@(record.serverID)];
            [self.state.byGuestKey removeObjectForKey:guestKey];
        }
        [self layoutSurfaces];
        return;
    }

    mosaic::windowserver::WindowFrame frame{
        (double)logicalFrame.origin.x, (double)logicalFrame.origin.y,
        (double)MAX(1.0, logicalFrame.size.width), (double)MAX(1.0, logicalFrame.size.height)
    };
    if (record == nil) {
        const auto serverID = self.state->server.createWindow("Guest", frame);
        if (serverID == 0) return;
        record = [[MosaicGuestWindowSurfaceRecord alloc] init];
        record.guestKey = windowID;
        record.serverID = serverID;
        self.state.byGuestKey[guestKey] = record;
        self.state.byServerID[@(serverID)] = record;
    }

    record.guestZ = zOrder;
    record.visible = visible;
    mosaic::windowserver::WindowMutation mutation;
    mutation.frame = frame;
    mutation.visible = visible;
    (void)self.state->server.mutateWindow(record.serverID, mutation);
    [self focusTopVisibleWindow];

    if (surfaceID != 0 && surfaceWidth != 0 && surfaceHeight != 0 && !record.usesSharedSurface) {
        MosaicMetalSurfaceView* view = [self ensureSurfaceViewForRecord:record];
        [view presentIOSurfaceWithID:surfaceID width:surfaceWidth height:surfaceHeight];
    }
    [self layoutSurfaces];
}

- (void)ensureFallbackRecordForWindowID:(uint64_t)windowID {
    if (windowID == 0 || self.state.byGuestKey[@(windowID)] != nil) return;
    const CGSize screen = self.logicalScreenSize.width > 0.0 && self.logicalScreenSize.height > 0.0
        ? self.logicalScreenSize : CGSizeMake(1194.0, 834.0);
    [self presentSurfaceWithID:0 width:0 height:0 windowID:windowID
                  logicalFrame:CGRectMake(0.0, 0.0, screen.width, screen.height)
                        zOrder:0 visible:YES alive:YES logicalScreenSize:screen];
}

- (void)sharedSurfaceBound:(NSNotification*)notification {
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf sharedSurfaceBound:notification]; });
        return;
    }
    NSDictionary* info = notification.userInfo;
    const uint64_t windowID = [info[MOSAICRunnerGPUWindowIDKey] unsignedLongLongValue];
    const uint32_t surfaceIndex = [info[MOSAICRunnerGPUSurfaceIndexKey] unsignedIntValue];
    IOSurface* surface = info[MOSAICRunnerGPUSurfaceKey];
    const NSUInteger width = [info[MOSAICRunnerGPUWidthKey] unsignedIntegerValue];
    const NSUInteger height = [info[MOSAICRunnerGPUHeightKey] unsignedIntegerValue];
    if (windowID == 0 || surfaceIndex > kMosaicMaximumSharedSurfaceIndex ||
        surface == nil || width == 0 || height == 0) return;

    [self ensureFallbackRecordForWindowID:windowID];
    MosaicGuestWindowSurfaceRecord* record = self.state.byGuestKey[@(windowID)];
    if (record == nil) return;
    if (record.slotBytes != NULL && record.slotLength >= sizeof(MosaicSurfaceSlotHeader)) {
        const auto* header = static_cast<const MosaicSurfaceSlotHeader*>(record.slotBytes);
        if (MosaicSurfaceSlotHeaderIsValid(header, record.slotLength)) {
            record.lastGeneration = __atomic_load_n(
                const_cast<uint32_t*>(&header->generation), __ATOMIC_ACQUIRE);
        }
    }
    MosaicMetalSurfaceView* view = [self ensureSurfaceViewForRecord:record];
    [view bindSharedIOSurface:surface width:width height:height];
    record.usesSharedSurface = YES;
    record.activeSharedSurfaceIndex = surfaceIndex;
    record.lastSharedGeneration = 0;
    [self layoutSurfaces];
}

- (void)sharedSurfaceUnbound:(NSNotification*)notification {
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf sharedSurfaceUnbound:notification]; });
        return;
    }
    NSDictionary* info = notification.userInfo;
    const uint64_t windowID = [info[MOSAICRunnerGPUWindowIDKey] unsignedLongLongValue];
    const uint32_t surfaceIndex = [info[MOSAICRunnerGPUSurfaceIndexKey] unsignedIntValue];
    MosaicGuestWindowSurfaceRecord* record = self.state.byGuestKey[@(windowID)];
    if (record == nil || !record.usesSharedSurface || record.activeSharedSurfaceIndex != surfaceIndex) return;
    record.usesSharedSurface = NO;
    record.activeSharedSurfaceIndex = 0;
    record.lastSharedGeneration = 0;
    [record.surfaceView clearSurface];
}

- (void)sharedSurfacePresented:(NSNotification*)notification {
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf sharedSurfacePresented:notification]; });
        return;
    }
    NSDictionary* info = notification.userInfo;
    MOSAICRunnerGPUFrameCompletion completion = info[MOSAICRunnerGPUCompletionKey];
    const uint64_t windowID = [info[MOSAICRunnerGPUWindowIDKey] unsignedLongLongValue];
    const uint32_t surfaceIndex = [info[MOSAICRunnerGPUSurfaceIndexKey] unsignedIntValue];
    const uint32_t generation = [info[MOSAICRunnerGPUGenerationKey] unsignedIntValue];
    MosaicGuestWindowSurfaceRecord* record = self.state.byGuestKey[@(windowID)];
    if (record == nil || !record.usesSharedSurface || record.activeSharedSurfaceIndex != surfaceIndex ||
        generation == 0 || generation == record.lastSharedGeneration || record.surfaceView == nil) {
        if (completion != nil) completion(NO);
        return;
    }
    record.lastSharedGeneration = generation;
    [record.surfaceView presentCurrentSurfaceWithCompletion:^(BOOL consumed) {
        if (completion != nil) completion(consumed);
    }];
}

- (BOOL)mapSurfaceSlot:(MosaicGuestWindowSurfaceRecord*)record path:(NSString*)path {
    if (record == nil || path.length == 0) return NO;
    [record unmapSlot];
    const int fd = open(path.fileSystemRepresentation, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NO;
    struct stat attributes = {};
    if (fstat(fd, &attributes) != 0 || attributes.st_size <= 0) { close(fd); return NO; }
    const size_t length = static_cast<size_t>(attributes.st_size);
    void* address = mmap(nullptr, length, PROT_READ, MAP_SHARED, fd, 0);
    if (address == MAP_FAILED) { close(fd); return NO; }
    const auto* header = static_cast<const MosaicSurfaceSlotHeader*>(address);
    if (!MosaicSurfaceSlotHeaderIsValid(header, length) || header->window_key != record.guestKey) {
        munmap(address, length); close(fd); return NO;
    }
    record.slotFd = fd;
    record.slotBytes = address;
    record.slotLength = length;
    record.slotPath = path;
    record.lastGeneration = record.usesSharedSurface
        ? __atomic_load_n(const_cast<uint32_t*>(&header->generation), __ATOMIC_ACQUIRE) : 0;
    return YES;
}

- (void)ensureSurfaceDisplayLink {
    if (self.displayLink != nil) return;
    MosaicGuestSurfaceTickProxy* proxy = [[MosaicGuestSurfaceTickProxy alloc] init];
    proxy.compositor = self;
    CADisplayLink* link = [CADisplayLink displayLinkWithTarget:proxy selector:@selector(tick:)];
    if (@available(iOS 15.0, *)) {
        link.preferredFrameRateRange = CAFrameRateRangeMake(20.0, 30.0, 30.0);
    } else {
        link.preferredFramesPerSecond = 30;
    }
    [link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSDefaultRunLoopMode];
    self.tickProxy = proxy;
    self.displayLink = link;
}

- (void)presentSurfaceSlotAtPath:(NSString*)path {
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf presentSurfaceSlotAtPath:path]; });
        return;
    }
    if (path.length == 0) return;
    const int fd = open(path.fileSystemRepresentation, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    struct stat attributes = {};
    if (fstat(fd, &attributes) != 0 || attributes.st_size <= 0) { close(fd); return; }
    const size_t length = static_cast<size_t>(attributes.st_size);
    void* address = mmap(nullptr, length, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (address == MAP_FAILED) return;
    const auto* header = static_cast<const MosaicSurfaceSlotHeader*>(address);
    const uint64_t windowKey = MosaicSurfaceSlotHeaderIsValid(header, length) ? header->window_key : 0;
    munmap(address, length);
    if (windowKey == 0) return;

    [self ensureFallbackRecordForWindowID:windowKey];
    MosaicGuestWindowSurfaceRecord* record = self.state.byGuestKey[@(windowKey)];
    if (record == nil || ![self mapSurfaceSlot:record path:path]) return;
    (void)[self ensureSurfaceViewForRecord:record];
    [self ensureSurfaceDisplayLink];
    [self layoutSurfaces];
    [self tickSurfaceSlots:nil];
}

- (void)tickSurfaceSlots:(nullable CADisplayLink*)link {
    (void)link;
    BOOL anyMapped = NO;
    for (MosaicGuestWindowSurfaceRecord* record in self.state.byGuestKey.allValues) {
        if (record.slotBytes == NULL || record.slotLength == 0) continue;
        anyMapped = YES;
        const auto* header = static_cast<const MosaicSurfaceSlotHeader*>(record.slotBytes);
        if (!MosaicSurfaceSlotHeaderIsValid(header, record.slotLength) ||
            header->window_key != record.guestKey) continue;
        const uint32_t generation = __atomic_load_n(
            const_cast<uint32_t*>(&header->generation), __ATOMIC_ACQUIRE);
        if (generation == 0 || generation == record.lastGeneration) continue;
        if (record.usesSharedSurface) {
            record.usesSharedSurface = NO;
            record.activeSharedSurfaceIndex = 0;
            record.lastSharedGeneration = 0;
            [record.surfaceView clearSurface];
        }
        const size_t bytes = MosaicSurfaceSlotBufferBytes(header->height, header->stride);
        const size_t offset = MosaicSurfaceSlotPixelOffsetForGeneration(
            generation, header->height, header->stride, record.slotLength);
        if (bytes == 0 || offset > record.slotLength || bytes > record.slotLength - offset) continue;
        MosaicMetalSurfaceView* view = [self ensureSurfaceViewForRecord:record];
        const uint8_t* pixels = static_cast<const uint8_t*>(record.slotBytes) + offset;
        [view presentBGRABytes:pixels width:header->width height:header->height bytesPerRow:header->stride];
        record.lastGeneration = generation;
    }
    if (!anyMapped && self.displayLink != nil) {
        [self.displayLink invalidate];
        self.displayLink = nil;
        self.tickProxy = nil;
    }
}

- (void)layoutSurfaces {
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf layoutSurfaces]; });
        return;
    }
    const auto snapshot = self.state->server.snapshot();
    for (const auto& window : snapshot.windows) {
        MosaicGuestWindowSurfaceRecord* record = self.state.byServerID[@(window.id)];
        if (record.surfaceView == nil) continue;
        record.surfaceView.frame = [self hostFrameForWindow:window];
        record.surfaceView.layer.zPosition = (CGFloat)window.zOrder;
        record.surfaceView.hidden = !window.visible;
        record.surfaceView.scaleToFill = YES;
    }
    UIView* canvas = self.canvasView;
    UIView* input = self.inputOverlayView;
    if (self.hasWindows && canvas != nil && input != nil && input.superview == canvas) {
        [canvas bringSubviewToFront:input];
    }
}

- (void)clearSurfaces {
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf clearSurfaces]; });
        return;
    }
    [self.displayLink invalidate];
    self.displayLink = nil;
    self.tickProxy = nil;
    for (MosaicGuestWindowSurfaceRecord* record in self.state.byGuestKey.allValues) {
        self.state->server.destroyWindow(record.serverID);
        [record unmapSlot];
        [record.surfaceView clearSurface];
        [record.surfaceView removeFromSuperview];
    }
    [self.state.byGuestKey removeAllObjects];
    [self.state.byServerID removeAllObjects];
}

@end

NS_ASSUME_NONNULL_END
