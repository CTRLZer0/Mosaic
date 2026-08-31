/*
 * Mosaic — reusable guest window compositor implementation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: protocol-neutral shared-IOSurface/SurfaceSlot presentation for guest
 *         top-level windows. Capability-shared GPU surfaces are sampled
 *         directly; SurfaceSlot remains the automatic CPU/failure fallback.
 * Changelog:
 * - 2026-09-01: release the active Metal IOSurface when its indexed capability is unbound.
 * - 2026-08-31: acknowledge shared frames only after host Metal consumption.
 * - 2026-08-31: consume per-runner XPC IOSurface capabilities without pixel copies.
 * - 2026-08-31: adapt SurfaceSlot pacing between 30/60 FPS by mapped frame cost.
 * - 2026-08-31: consume double-buffered SurfaceSlot frames with paced Metal presentation.
 * - 2026-08-31: extracted from the Qt QPA host compositor.
 */
#import "MosaicGuestWindowCompositor.h"

#import "MosaicMetalSurfaceView.h"
#import "MosaicRunnerGPUBridge.h"

#include <mosaic/core/SurfaceSlot.h>

#import <IOSurface/IOSurface.h>
#import <QuartzCore/QuartzCore.h>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

NS_ASSUME_NONNULL_BEGIN

static const size_t kMosaicHeavySurfaceSlotBytes = 12u * 1024u * 1024u;
static const NSInteger kMosaicInteractiveSurfaceFPS = 60;
static const NSInteger kMosaicHeavySurfaceFPS = 30;
static const uint32_t kMosaicMaximumSharedSurfaceIndex = 7u;

@class MosaicGuestWindowCompositor;

@interface MosaicGuestSurfaceTickProxy : NSObject
@property(nonatomic, weak) MosaicGuestWindowCompositor* compositor;
- (void)tick:(CADisplayLink*)link;
@end

@interface MosaicGuestWindowSurfaceRecord : NSObject
@property(nonatomic, strong, nullable) MosaicMetalSurfaceView* surfaceView;
@property(nonatomic, assign) CGRect logicalFrame;
@property(nonatomic, assign) NSInteger zOrder;
@property(nonatomic, assign) BOOL visible;
@property(nonatomic, copy, nullable) NSString* slotPath;
@property(nonatomic, assign) const void* slotBytes;
@property(nonatomic, assign) size_t slotLength;
@property(nonatomic, assign) int slotFd;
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
    if (_slotBytes != NULL && _slotLength != 0) munmap((void*)_slotBytes, _slotLength);
    if (_slotFd >= 0) close(_slotFd);
    _slotBytes = NULL;
    _slotLength = 0;
    _slotFd = -1;
    _slotPath = nil;
    _lastGeneration = 0;
}
- (void)dealloc { [self unmapSlot]; }
@end

@interface MosaicGuestWindowCompositor ()
@property(nonatomic, weak) UIView* canvasView;
@property(nonatomic, weak) UIView* inputOverlayView;
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, MosaicGuestWindowSurfaceRecord*>* records;
@property(nonatomic, readwrite) CGSize logicalScreenSize;
@property(nonatomic, strong, nullable) CADisplayLink* displayLink;
@property(nonatomic, strong, nullable) MosaicGuestSurfaceTickProxy* tickProxy;
- (void)tickSurfaceSlots:(nullable CADisplayLink*)link;
- (void)updateSurfaceDisplayLinkPacing;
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
        _records = [NSMutableDictionary dictionary];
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

- (BOOL)hasWindows {
    for (MosaicGuestWindowSurfaceRecord* record in self.records.allValues) {
        if (record.surfaceView != nil) return YES;
    }
    return NO;
}

- (MosaicMetalSurfaceView*)ensureSurfaceViewForRecord:(MosaicGuestWindowSurfaceRecord*)record {
    if (record.surfaceView != nil) return record.surfaceView;
    UIView* canvasView = self.canvasView;
    if (canvasView == nil) return nil;
    MosaicMetalSurfaceView* surfaceView = [[MosaicMetalSurfaceView alloc] initWithFrame:CGRectZero];
    surfaceView.scaleToFill = YES;
    surfaceView.userInteractionEnabled = NO;
    surfaceView.autoresizingMask = UIViewAutoresizingNone;
    [canvasView addSubview:surfaceView];
    record.surfaceView = surfaceView;
    return surfaceView;
}

- (CGRect)hostFrameForLogicalFrame:(CGRect)frame {
    const CGSize screenSize = self.logicalScreenSize;
    const CGSize bounds = self.canvasView.bounds.size;
    if (screenSize.width <= 0.0 || screenSize.height <= 0.0 ||
        bounds.width <= 0.0 || bounds.height <= 0.0) return CGRectZero;

    const BOOL coversScreen =
        frame.origin.x <= 1.0 && frame.origin.y <= 1.0 &&
        frame.size.width >= screenSize.width - 2.0 &&
        frame.size.height >= screenSize.height - 2.0;
    if (coversScreen) return CGRectMake(0.0, 0.0, bounds.width, bounds.height);

    const CGFloat scale = MIN(bounds.width / screenSize.width,
                              bounds.height / screenSize.height);
    const CGSize fitted = CGSizeMake(screenSize.width * scale, screenSize.height * scale);
    const CGPoint origin = CGPointMake((bounds.width - fitted.width) * 0.5,
                                       (bounds.height - fitted.height) * 0.5);
    return CGRectMake(origin.x + frame.origin.x * scale,
                      origin.y + frame.origin.y * scale,
                      MAX(1.0, frame.size.width * scale),
                      MAX(1.0, frame.size.height * scale));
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
    NSNumber* key = @(windowID);
    MosaicGuestWindowSurfaceRecord* record = self.records[key];
    if (!alive) {
        if (record != nil) {
            [record unmapSlot];
            record.usesSharedSurface = NO;
            record.activeSharedSurfaceIndex = 0;
            record.lastSharedGeneration = 0;
            [record.surfaceView clearSurface];
            [record.surfaceView removeFromSuperview];
            [self.records removeObjectForKey:key];
        }
        [self updateSurfaceDisplayLinkPacing];
        [self layoutSurfaces];
        return;
    }

    if (record == nil) {
        record = [[MosaicGuestWindowSurfaceRecord alloc] init];
        self.records[key] = record;
    }
    record.logicalFrame = CGRectMake(logicalFrame.origin.x, logicalFrame.origin.y,
                                     MAX(1.0, logicalFrame.size.width),
                                     MAX(1.0, logicalFrame.size.height));
    record.zOrder = zOrder;
    record.visible = visible;
    if (surfaceID != 0 && surfaceWidth != 0 && surfaceHeight != 0 && !record.usesSharedSurface) {
        MosaicMetalSurfaceView* view = [self ensureSurfaceViewForRecord:record];
        [view presentIOSurfaceWithID:surfaceID width:surfaceWidth height:surfaceHeight];
    }
    [self layoutSurfaces];
}

- (void)ensureFallbackRecordForWindowID:(uint64_t)windowID {
    if (windowID == 0 || self.records[@(windowID)] != nil) return;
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
    MosaicGuestWindowSurfaceRecord* record = self.records[@(windowID)];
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
    MosaicGuestWindowSurfaceRecord* record = self.records[@(windowID)];
    if (windowID == 0 || surfaceIndex > kMosaicMaximumSharedSurfaceIndex || record == nil ||
        !record.usesSharedSurface || record.activeSharedSurfaceIndex != surfaceIndex) {
        return;
    }

    record.usesSharedSurface = NO;
    record.activeSharedSurfaceIndex = 0;
    record.lastSharedGeneration = 0;
    [record.surfaceView clearSurface];
    // A mapped SurfaceSlot remains available as the automatic recovery path.
    // The next published CPU generation will repopulate the same view.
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
    MosaicGuestWindowSurfaceRecord* record = self.records[@(windowID)];
    if (windowID == 0 || surfaceIndex > kMosaicMaximumSharedSurfaceIndex || generation == 0 ||
        record == nil || !record.usesSharedSurface ||
        record.activeSharedSurfaceIndex != surfaceIndex ||
        generation == record.lastSharedGeneration || record.surfaceView == nil) {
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
    if (fstat(fd, &attributes) != 0 || attributes.st_size < (off_t)sizeof(MosaicSurfaceSlotHeader)) {
        close(fd);
        return NO;
    }
    const size_t length = static_cast<size_t>(attributes.st_size);
    void* address = mmap(nullptr, length, PROT_READ, MAP_SHARED, fd, 0);
    if (address == MAP_FAILED) { close(fd); return NO; }
    const auto* header = static_cast<const MosaicSurfaceSlotHeader*>(address);
    if (!MosaicSurfaceSlotHeaderIsValid(header, length)) {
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

- (void)updateSurfaceDisplayLinkPacing {
    CADisplayLink* link = self.displayLink;
    if (link == nil) return;
    size_t aggregateBytes = 0;
    NSUInteger mappedCount = 0;
    for (MosaicGuestWindowSurfaceRecord* record in self.records.allValues) {
        if (record.slotBytes == NULL || record.slotLength < sizeof(MosaicSurfaceSlotHeader)) continue;
        const auto* header = static_cast<const MosaicSurfaceSlotHeader*>(record.slotBytes);
        if (!MosaicSurfaceSlotHeaderIsValid(header, record.slotLength)) continue;
        const size_t bytes = MosaicSurfaceSlotBufferBytes(header->height, header->stride);
        if (bytes == 0) continue;
        ++mappedCount;
        if (aggregateBytes > SIZE_MAX - bytes) { aggregateBytes = SIZE_MAX; break; }
        aggregateBytes += bytes;
    }
    const BOOL heavy = mappedCount > 2 || aggregateBytes > kMosaicHeavySurfaceSlotBytes;
    const NSInteger target = heavy ? kMosaicHeavySurfaceFPS : kMosaicInteractiveSurfaceFPS;
    if (@available(iOS 15.0, *)) {
        const NSInteger displayMaximum = MAX(30, self.canvasView.window.screen.maximumFramesPerSecond);
        const NSInteger boundedTarget = MIN(target, displayMaximum);
        link.preferredFrameRateRange = heavy
            ? CAFrameRateRangeMake(20.0, 30.0, 30.0)
            : CAFrameRateRangeMake(30.0, (float)boundedTarget, (float)boundedTarget);
    } else {
        link.preferredFramesPerSecond = target;
    }
}

- (void)ensureSurfaceDisplayLink {
    if (self.displayLink != nil) { [self updateSurfaceDisplayLinkPacing]; return; }
    MosaicGuestSurfaceTickProxy* proxy = [[MosaicGuestSurfaceTickProxy alloc] init];
    proxy.compositor = self;
    CADisplayLink* link = [CADisplayLink displayLinkWithTarget:proxy selector:@selector(tick:)];
    [link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSDefaultRunLoopMode];
    self.tickProxy = proxy;
    self.displayLink = link;
    [self updateSurfaceDisplayLinkPacing];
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
    if (fstat(fd, &attributes) != 0 || attributes.st_size < (off_t)sizeof(MosaicSurfaceSlotHeader)) {
        close(fd); return;
    }
    const size_t length = static_cast<size_t>(attributes.st_size);
    void* headerAddress = mmap(nullptr, length, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (headerAddress == MAP_FAILED) return;
    const auto* header = static_cast<const MosaicSurfaceSlotHeader*>(headerAddress);
    const uint64_t windowKey = MosaicSurfaceSlotHeaderIsValid(header, length) ? header->window_key : 0;
    munmap(headerAddress, length);
    if (windowKey == 0) return;

    [self ensureFallbackRecordForWindowID:windowKey];
    MosaicGuestWindowSurfaceRecord* record = self.records[@(windowKey)];
    if (record == nil || ![self mapSurfaceSlot:record path:path]) return;
    (void)[self ensureSurfaceViewForRecord:record];
    [self ensureSurfaceDisplayLink];
    [self layoutSurfaces];
    [self tickSurfaceSlots:nil];
}

- (void)tickSurfaceSlots:(nullable CADisplayLink*)link {
    (void)link;
    BOOL anyMapped = NO;
    for (NSNumber* key in self.records) {
        MosaicGuestWindowSurfaceRecord* record = self.records[key];
        if (record.slotBytes == NULL || record.slotLength == 0) continue;
        anyMapped = YES;
        const auto* header = static_cast<const MosaicSurfaceSlotHeader*>(record.slotBytes);
        if (!MosaicSurfaceSlotHeaderIsValid(header, record.slotLength) ||
            header->window_key != key.unsignedLongLongValue) continue;
        const uint32_t generation = __atomic_load_n(
            const_cast<uint32_t*>(&header->generation), __ATOMIC_ACQUIRE);
        if (generation == 0 || generation == record.lastGeneration) continue;

        if (record.usesSharedSurface) {
            record.usesSharedSurface = NO;
            record.activeSharedSurfaceIndex = 0;
            record.lastSharedGeneration = 0;
            [record.surfaceView clearSurface];
        }

        const size_t bufferBytes = MosaicSurfaceSlotBufferBytes(header->height, header->stride);
        const size_t offset = MosaicSurfaceSlotPixelOffsetForGeneration(
            generation, header->height, header->stride, record.slotLength);
        if (bufferBytes == 0 || offset > record.slotLength || bufferBytes > record.slotLength - offset) continue;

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
    if (self.logicalScreenSize.width <= 0.0 || self.logicalScreenSize.height <= 0.0) return;
    for (MosaicGuestWindowSurfaceRecord* record in self.records.allValues) {
        if (record.surfaceView == nil) continue;
        record.surfaceView.frame = [self hostFrameForLogicalFrame:record.logicalFrame];
        record.surfaceView.layer.zPosition = (CGFloat)record.zOrder;
        record.surfaceView.hidden = !record.visible;
        record.surfaceView.scaleToFill = YES;
    }
    UIView* canvasView = self.canvasView;
    UIView* inputOverlayView = self.inputOverlayView;
    if (self.hasWindows && canvasView != nil && inputOverlayView != nil && inputOverlayView.superview == canvasView) {
        [canvasView bringSubviewToFront:inputOverlayView];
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
    for (MosaicGuestWindowSurfaceRecord* record in self.records.allValues) {
        [record unmapSlot];
        record.usesSharedSurface = NO;
        record.activeSharedSurfaceIndex = 0;
        record.lastSharedGeneration = 0;
        [record.surfaceView clearSurface];
        [record.surfaceView removeFromSuperview];
    }
    [self.records removeAllObjects];
}

@end

NS_ASSUME_NONNULL_END
