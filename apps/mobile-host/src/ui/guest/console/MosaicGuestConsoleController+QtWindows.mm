/*
 * Mosaic — WindowServer-backed guest surface presentation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: maps toolkit-neutral guest windows onto mosaic::windowserver and
 * presents each attached BGRA slot with a host Metal layer. Geometry, z-order
 * and focus come from WindowServer snapshots; pixels come from app-group
 * surface files because IOSurfaceLookup cannot cross the runner boundary.
 * Changelog:
 * - 2026-08-31 — restore the historical 30 FPS host pacing contract and pause
 *   surface copies while UIKit is tracking window gestures.
 * - 2026-08-31 — override viewDidLayoutSubviews on this class only; exchanging the
 *   inherited UIKit IMP mutated UIViewController and crashed the desktop at launch.
 * - 2026-08-31 — mmap double-buffered BGRA slots and sample them on a display link.
 * - 2026-08-31 — drive the Qt/guest presenter from WindowServer instead of a
 *   parallel per-toolkit view dictionary.
 * - 2026-08-31 — map a screen-covering Qt window onto the full Mosaic content view.
 * - 2026-08-30 — scope the layout hook to MosaicGuestConsoleController without mutating UIViewController.
 * - 2026-08-30 — relayout every Qt window after host bounds/split-view/orientation changes.
 */
#import "MosaicGuestConsoleController.h"

#import "MosaicMetalSurfaceView.h"
#import "MosaicPerformanceHUD.h"

#include <mosaic/core/SurfaceSlot.h>
#include <mosaic/windowserver/WindowServer.h>

#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static char kMosaicWindowServerStateStorage;
static const void* const kMosaicWindowServerStateKey = &kMosaicWindowServerStateStorage;

NS_ASSUME_NONNULL_BEGIN

@interface MosaicGuestConsoleController (MosaicQtSurfaceTick)
- (void)mosaic_tickGuestSurfaces:(nullable CADisplayLink*)link;
@end

@interface MosaicGuestSurfaceTickProxy : NSObject
@property(nonatomic, weak) MosaicGuestConsoleController* controller;
- (void)tick:(CADisplayLink*)link;
@end

@implementation MosaicGuestSurfaceTickProxy
- (void)tick:(CADisplayLink*)link {
    [self.controller mosaic_tickGuestSurfaces:link];
}
@end

@interface MosaicGuestWindowRecord : NSObject
@property(nonatomic, strong) MosaicMetalSurfaceView* surfaceView;
@property(nonatomic, copy, nullable) NSString* slotPath;
@property(nonatomic, assign) const void* slotBytes;
@property(nonatomic, assign) size_t slotLength;
@property(nonatomic, assign) int slotFd;
@property(nonatomic, assign) uint64_t guestKey;
@property(nonatomic, assign) mosaic::windowserver::WindowID serverID;
@property(nonatomic, assign) NSInteger guestZ;
@property(nonatomic, assign) BOOL visible;
@property(nonatomic, assign) uint32_t lastGeneration;
@end

@implementation MosaicGuestWindowRecord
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
}
- (void)dealloc { [self unmapSlot]; }
@end

@interface MosaicGuestWindowServerState : NSObject {
    mosaic::windowserver::WindowServer _server;
}
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, MosaicGuestWindowRecord*>* byGuestKey;
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, MosaicGuestWindowRecord*>* byServerID;
@property(nonatomic, strong, nullable) CADisplayLink* displayLink;
@property(nonatomic, strong, nullable) MosaicGuestSurfaceTickProxy* tickProxy;
@property(nonatomic, assign) CGSize screenSize;
- (mosaic::windowserver::WindowServer&)server;
@end

@implementation MosaicGuestWindowServerState
- (instancetype)init {
    self = [super init];
    if (self != nil) {
        _byGuestKey = [NSMutableDictionary dictionary];
        _byServerID = [NSMutableDictionary dictionary];
    }
    return self;
}
- (mosaic::windowserver::WindowServer&)server { return _server; }
- (void)stopDisplayLink {
    [_displayLink invalidate];
    _displayLink = nil;
    _tickProxy = nil;
}
- (void)dealloc { [self stopDisplayLink]; }
@end

@interface MosaicGuestConsoleController (MosaicQtWindowsPrivate)
@property(nonatomic, strong) UITextView* consoleView;
@property(nonatomic, strong) UIActivityIndicatorView* activityView;
@property(nonatomic, strong) UIView* guestSurfaceView;
@property(nonatomic, strong) UIView* guestCanvasView;
@property(nonatomic, strong) MosaicMetalSurfaceView* guestMetalView;
@property(nonatomic, strong) UIImageView* guestImageView;
@property(nonatomic, strong) UIButton* guestCloseButton;
@property(nonatomic, assign) CGSize guestLogicalSize;
@property(nonatomic, copy, nullable) NSString* guestInputKey;
- (nullable MosaicPerformanceHUDView*)mosaic_performanceHUD;
@end

@implementation MosaicGuestConsoleController (MosaicQtWindows)

- (MosaicGuestWindowServerState*)mosaic_windowServerState {
    MosaicGuestWindowServerState* state = objc_getAssociatedObject(self, kMosaicWindowServerStateKey);
    if (state != nil) return state;
    state = [[MosaicGuestWindowServerState alloc] init];
    objc_setAssociatedObject(self, kMosaicWindowServerStateKey, state,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return state;
}

- (CGRect)mosaic_qtHostFrameForLogicalFrame:(CGRect)frame screenSize:(CGSize)screenSize {
    const CGSize bounds = self.guestCanvasView.bounds.size;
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

- (void)mosaic_layoutFromWindowServer {
    MosaicGuestWindowServerState* state = [self mosaic_windowServerState];
    const mosaic::windowserver::WindowSnapshot snapshot = state.server.snapshot();
    const CGSize screenSize = state.screenSize.width > 0.0 ? state.screenSize : self.guestLogicalSize;
    for (const auto& window : snapshot.windows) {
        MosaicGuestWindowRecord* record = state.byServerID[@(window.id)];
        if (record.surfaceView == nil) continue;
        record.surfaceView.frame = [self mosaic_qtHostFrameForLogicalFrame:CGRectMake(
            window.frame.x, window.frame.y, window.frame.width, window.frame.height)
                                                               screenSize:screenSize];
        record.surfaceView.layer.zPosition = (CGFloat)window.zOrder;
        record.surfaceView.hidden = !window.visible;
        record.surfaceView.scaleToFill = YES;
    }
    if (state.byGuestKey.count > 0) [self.guestCanvasView bringSubviewToFront:self.guestImageView];
}

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    [self mosaic_layoutFromWindowServer];
}

- (void)mosaic_presentQtWindowSurfaceWithID:(uint32_t)surfaceID
                                      width:(NSUInteger)surfaceWidth
                                     height:(NSUInteger)surfaceHeight
                                   inputKey:(NSString*)inputKey
                                   windowID:(uint64_t)windowID
                                          x:(NSInteger)x
                                          y:(NSInteger)y
                                      width:(NSInteger)windowWidth
                                     height:(NSInteger)windowHeight
                                     zOrder:(NSInteger)zOrder
                                    visible:(BOOL)visible
                                      alive:(BOOL)alive
                                screenWidth:(NSInteger)screenWidth
                               screenHeight:(NSInteger)screenHeight {
    (void)surfaceID;
    (void)surfaceWidth;
    (void)surfaceHeight;
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{
            [weakSelf mosaic_presentQtWindowSurfaceWithID:surfaceID
                                                    width:surfaceWidth
                                                   height:surfaceHeight
                                                 inputKey:inputKey
                                                 windowID:windowID
                                                        x:x y:y
                                                    width:windowWidth
                                                   height:windowHeight
                                                   zOrder:zOrder
                                                  visible:visible
                                                    alive:alive
                                              screenWidth:screenWidth
                                             screenHeight:screenHeight];
        });
        return;
    }
    if (windowID == 0 || screenWidth <= 0 || screenHeight <= 0) return;

    MosaicGuestWindowServerState* state = [self mosaic_windowServerState];
    state.screenSize = CGSizeMake((CGFloat)screenWidth, (CGFloat)screenHeight);
    self.guestLogicalSize = state.screenSize;
    if (inputKey.length > 0) self.guestInputKey = inputKey;

    NSNumber* guestKey = @(windowID);
    MosaicGuestWindowRecord* record = state.byGuestKey[guestKey];

    if (!alive) {
        if (record != nil) {
            state.server.destroyWindow(record.serverID);
            [record.surfaceView clearSurface];
            [record.surfaceView removeFromSuperview];
            [state.byServerID removeObjectForKey:@(record.serverID)];
            [state.byGuestKey removeObjectForKey:guestKey];
        }
        [self mosaic_layoutFromWindowServer];
        return;
    }

    mosaic::windowserver::WindowFrame frame{
        (double)x, (double)y,
        (double)MAX(1, windowWidth), (double)MAX(1, windowHeight)
    };

    if (record == nil) {
        const mosaic::windowserver::WindowID serverID =
            state.server.createWindow("Guest", frame);
        if (serverID == 0) return;
        record = [[MosaicGuestWindowRecord alloc] init];
        record.guestKey = windowID;
        record.serverID = serverID;
        record.surfaceView = [[MosaicMetalSurfaceView alloc] initWithFrame:CGRectZero];
        record.surfaceView.scaleToFill = YES;
        record.surfaceView.userInteractionEnabled = NO;
        record.surfaceView.autoresizingMask = UIViewAutoresizingNone;
        [self.guestCanvasView addSubview:record.surfaceView];
        state.byGuestKey[guestKey] = record;
        state.byServerID[@(serverID)] = record;
    }

    record.guestZ = zOrder;
    record.visible = visible;
    mosaic::windowserver::WindowMutation mutation;
    mutation.frame = frame;
    mutation.visible = visible ? true : false;
    (void)state.server.mutateWindow(record.serverID, mutation);

    NSInteger topZ = NSIntegerMin;
    mosaic::windowserver::WindowID topID = 0;
    for (MosaicGuestWindowRecord* candidate in state.byGuestKey.allValues) {
        if (!candidate.visible) continue;
        if (topID == 0 || candidate.guestZ >= topZ) {
            topZ = candidate.guestZ;
            topID = candidate.serverID;
        }
    }
    const auto focused = state.server.focusedWindow();
    if (topID != 0 && (!focused.has_value() || *focused != topID)) {
        (void)state.server.focusWindow(topID);
    }

    self.consoleView.hidden = YES;
    self.guestSurfaceView.hidden = NO;
    [self.navigationController setNavigationBarHidden:YES animated:NO];
    self.guestCloseButton.hidden = NO;
    [self.activityView stopAnimating];
    self.guestMetalView.hidden = YES;
    [self.guestMetalView clearSurface];
    self.guestImageView.hidden = NO;

    [self mosaic_layoutFromWindowServer];
    [record.surfaceView setNeedsLayout];
    [record.surfaceView layoutIfNeeded];
    [self.guestCanvasView bringSubviewToFront:self.guestImageView];
    if (!self.guestImageView.isFirstResponder) [self.guestImageView becomeFirstResponder];
}

- (void)mosaic_ensureSurfaceDisplayLink {
    MosaicGuestWindowServerState* state = [self mosaic_windowServerState];
    if (state.displayLink != nil) return;
    MosaicGuestSurfaceTickProxy* proxy = [[MosaicGuestSurfaceTickProxy alloc] init];
    proxy.controller = self;
    CADisplayLink* link = [CADisplayLink displayLinkWithTarget:proxy
                                                      selector:@selector(tick:)];
    // FreeCAD can publish at ProMotion refresh rates while each host tick copies
    // a full BGRA buffer. The original presenter deliberately capped this work
    // at 30 FPS so input/window actions always get main-run-loop time. Default
    // mode also pauses presentation briefly while UIKit tracks a gesture.
    if (@available(iOS 15.0, *)) {
        link.preferredFrameRateRange = CAFrameRateRangeMake(20.0, 30.0, 30.0);
    } else {
        link.preferredFramesPerSecond = 30;
    }
    [link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSDefaultRunLoopMode];
    state.tickProxy = proxy;
    state.displayLink = link;
}

- (BOOL)mosaic_mapSurfaceSlot:(MosaicGuestWindowRecord*)record path:(NSString*)path {
    if (record == nil || path.length == 0) return NO;
    [record unmapSlot];
    const int fd = open(path.fileSystemRepresentation, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NO;
    struct stat attributes = {};
    if (fstat(fd, &attributes) != 0 || attributes.st_size <= 0) {
        close(fd);
        return NO;
    }
    const size_t length = static_cast<size_t>(attributes.st_size);
    void* address = mmap(nullptr, length, PROT_READ, MAP_SHARED, fd, 0);
    if (address == MAP_FAILED) {
        close(fd);
        return NO;
    }
    record.slotFd = fd;
    record.slotBytes = address;
    record.slotLength = length;
    record.slotPath = path;
    return YES;
}

- (void)mosaic_tickGuestSurfaces:(nullable CADisplayLink*)link {
    (void)link;
    MosaicGuestWindowServerState* state = objc_getAssociatedObject(self, kMosaicWindowServerStateKey);
    if (state == nil) return;
    BOOL presented = NO;
    for (MosaicGuestWindowRecord* record in state.byGuestKey.allValues) {
        if (record.slotBytes == NULL || record.surfaceView == nil) continue;
        const auto* header = static_cast<const MosaicSurfaceSlotHeader*>(record.slotBytes);
        if (!MosaicSurfaceSlotHeaderIsValid(header, record.slotLength)) continue;
        const uint32_t generation = __atomic_load_n(
            const_cast<uint32_t*>(&header->generation), __ATOMIC_ACQUIRE);
        if (generation == 0 || generation == record.lastGeneration) continue;
        const size_t offset = MosaicSurfaceSlotPixelOffsetForGeneration(
            generation, header->height, header->stride, record.slotLength);
        if (offset + MosaicSurfaceSlotBufferBytes(header->height, header->stride) > record.slotLength) {
            continue;
        }
        const uint8_t* pixels = static_cast<const uint8_t*>(record.slotBytes) + offset;
        [record.surfaceView presentBGRABytes:pixels
                                       width:header->width
                                      height:header->height
                                 bytesPerRow:header->stride];
        record.lastGeneration = generation;
        presented = YES;
    }
    if (presented) [[self mosaic_performanceHUD] notePresentedFrame];
}

- (void)mosaic_presentGuestSurfaceAtPath:(NSString*)path {
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{
            [weakSelf mosaic_presentGuestSurfaceAtPath:path];
        });
        return;
    }
    if (path.length == 0) return;
    const int fd = open(path.fileSystemRepresentation, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    struct stat attributes = {};
    if (fstat(fd, &attributes) != 0 || attributes.st_size < (off_t)sizeof(MosaicSurfaceSlotHeader)) {
        close(fd);
        return;
    }
    const size_t length = static_cast<size_t>(attributes.st_size);
    void* address = mmap(nullptr, length, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (address == MAP_FAILED) return;
    const auto* header = static_cast<const MosaicSurfaceSlotHeader*>(address);
    const uint64_t windowKey = MosaicSurfaceSlotHeaderIsValid(header, length)
        ? header->window_key : 0;
    munmap(address, length);
    if (windowKey == 0) return;

    MosaicGuestWindowServerState* state = [self mosaic_windowServerState];
    MosaicGuestWindowRecord* record = state.byGuestKey[@(windowKey)];
    if (record == nil) {
        const NSInteger screenWidth = state.screenSize.width >= 1.0
            ? (NSInteger)state.screenSize.width : 1194;
        const NSInteger screenHeight = state.screenSize.height >= 1.0
            ? (NSInteger)state.screenSize.height : 834;
        [self mosaic_presentQtWindowSurfaceWithID:0
                                            width:1 height:1
                                         inputKey:self.guestInputKey
                                         windowID:windowKey
                                                x:0 y:0
                                            width:screenWidth
                                           height:screenHeight
                                           zOrder:0
                                          visible:YES
                                            alive:YES
                                      screenWidth:screenWidth
                                     screenHeight:screenHeight];
        record = state.byGuestKey[@(windowKey)];
    }
    if (record == nil) return;
    self.guestImageView.hidden = NO;
    self.guestImageView.userInteractionEnabled = YES;
    [self.guestCanvasView bringSubviewToFront:self.guestImageView];
    if ([self mosaic_mapSurfaceSlot:record path:path]) [self mosaic_ensureSurfaceDisplayLink];
    [self mosaic_tickGuestSurfaces:nil];
}

- (void)mosaic_clearQtWindowSurfaces {
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf mosaic_clearQtWindowSurfaces]; });
        return;
    }
    MosaicGuestWindowServerState* state = [self mosaic_windowServerState];
    [state stopDisplayLink];
    for (MosaicGuestWindowRecord* record in state.byGuestKey.allValues) {
        state.server.destroyWindow(record.serverID);
        [record unmapSlot];
        [record.surfaceView clearSurface];
        [record.surfaceView removeFromSuperview];
    }
    [state.byGuestKey removeAllObjects];
    [state.byServerID removeAllObjects];
}

@end

NS_ASSUME_NONNULL_END
