/*
 * Mosaic — reusable guest window compositor implementation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: protocol-neutral IOSurface/Metal presentation for guest top-level
 *         windows, preserving the window path validated by Qt and FreeCAD.
 * Changelog:
 * - 2026-08-31: use shared Metal presenter's per-window fill mode.
 * - 2026-08-31: extracted from the Qt QPA host compositor.
 */
#import "MosaicGuestWindowCompositor.h"

#import "MosaicMetalSurfaceView.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicGuestWindowSurfaceRecord : NSObject
@property(nonatomic, strong) MosaicMetalSurfaceView* surfaceView;
@property(nonatomic, assign) CGRect logicalFrame;
@property(nonatomic, assign) NSInteger zOrder;
@property(nonatomic, assign) BOOL visible;
@end

@implementation MosaicGuestWindowSurfaceRecord
@end

@interface MosaicGuestWindowCompositor ()
@property(nonatomic, weak) UIView* canvasView;
@property(nonatomic, weak) UIView* inputOverlayView;
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, MosaicGuestWindowSurfaceRecord*>* records;
@property(nonatomic, readwrite) CGSize logicalScreenSize;
@end

@implementation MosaicGuestWindowCompositor

- (instancetype)initWithCanvasView:(UIView*)canvasView
                  inputOverlayView:(UIView*)inputOverlayView {
    self = [super init];
    if (self != nil) {
        _canvasView = canvasView;
        _inputOverlayView = inputOverlayView;
        _records = [NSMutableDictionary dictionary];
    }
    return self;
}

- (BOOL)hasWindows {
    return self.records.count != 0;
}

- (CGRect)hostFrameForLogicalFrame:(CGRect)frame {
    const CGSize screenSize = self.logicalScreenSize;
    const CGSize bounds = self.canvasView.bounds.size;
    if (screenSize.width <= 0.0 || screenSize.height <= 0.0 ||
        bounds.width <= 0.0 || bounds.height <= 0.0) return CGRectZero;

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
            [weakSelf presentSurfaceWithID:surfaceID
                                    width:surfaceWidth
                                   height:surfaceHeight
                                 windowID:windowID
                             logicalFrame:logicalFrame
                                   zOrder:zOrder
                                  visible:visible
                                    alive:alive
                        logicalScreenSize:logicalScreenSize];
        });
        return;
    }
    if (windowID == 0 || logicalScreenSize.width <= 0.0 || logicalScreenSize.height <= 0.0) return;

    self.logicalScreenSize = logicalScreenSize;
    NSNumber* key = @(windowID);
    MosaicGuestWindowSurfaceRecord* record = self.records[key];

    if (!alive) {
        if (record != nil) {
            [record.surfaceView clearSurface];
            [record.surfaceView removeFromSuperview];
            [self.records removeObjectForKey:key];
        }
        [self layoutSurfaces];
        return;
    }

    if (record == nil) {
        // Window metadata often precedes the first software or GL flush. Do
        // not allocate a Metal view until an IOSurface is actually published.
        if (surfaceID == 0 || surfaceWidth == 0 || surfaceHeight == 0) {
            [self layoutSurfaces];
            return;
        }
        UIView* canvasView = self.canvasView;
        if (canvasView == nil) return;
        record = [[MosaicGuestWindowSurfaceRecord alloc] init];
        record.surfaceView = [[MosaicMetalSurfaceView alloc] initWithFrame:CGRectZero];
        // The record frame is already the WindowServer-owned guest window
        // aspect. Re-applying aspect-fit inside the Metal view causes nested
        // letterboxing. This is the same policy used by the latest Qt path.
        record.surfaceView.scaleToFill = YES;
        record.surfaceView.userInteractionEnabled = NO;
        record.surfaceView.autoresizingMask = UIViewAutoresizingNone;
        [canvasView addSubview:record.surfaceView];
        self.records[key] = record;
    }

    record.logicalFrame = CGRectMake(logicalFrame.origin.x,
                                     logicalFrame.origin.y,
                                     MAX(1.0, logicalFrame.size.width),
                                     MAX(1.0, logicalFrame.size.height));
    record.zOrder = zOrder;
    record.visible = visible;

    [self layoutSurfaces];
    if (surfaceID != 0 && surfaceWidth != 0 && surfaceHeight != 0) {
        [record.surfaceView presentIOSurfaceWithID:surfaceID
                                            width:surfaceWidth
                                           height:surfaceHeight];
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
        record.surfaceView.frame = [self hostFrameForLogicalFrame:record.logicalFrame];
        record.surfaceView.layer.zPosition = (CGFloat)record.zOrder;
        record.surfaceView.hidden = !record.visible;
    }

    UIView* canvasView = self.canvasView;
    UIView* inputOverlayView = self.inputOverlayView;
    if (self.records.count != 0 && canvasView != nil && inputOverlayView != nil &&
        inputOverlayView.superview == canvasView) {
        // One transparent overlay keeps input in guest screen space while all
        // runtime-specific windows retain their own z-order underneath.
        [canvasView bringSubviewToFront:inputOverlayView];
    }
}

- (void)clearSurfaces {
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf clearSurfaces]; });
        return;
    }
    for (MosaicGuestWindowSurfaceRecord* record in self.records.allValues) {
        [record.surfaceView clearSurface];
        [record.surfaceView removeFromSuperview];
    }
    [self.records removeAllObjects];
}

@end

NS_ASSUME_NONNULL_END
