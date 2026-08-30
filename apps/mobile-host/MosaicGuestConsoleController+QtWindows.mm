/*
 * Mosaic — native Qt multi-window surface presentation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: presents each QPA top-level window as an independent IOSurface-backed
 * Metal view, preserving guest geometry, visibility and stacking instead of
 * collapsing all Qt backing stores into the last published surface.
 * Changelog:
 * - 2026-08-30 — scope the layout hook to MosaicGuestConsoleController without mutating UIViewController.
 * - 2026-08-30 — relayout every Qt window after host bounds/split-view/orientation changes.
 */
#import "MosaicGuestConsoleController.h"

#import "MosaicMetalSurfaceView.h"

#import <objc/runtime.h>

NS_ASSUME_NONNULL_BEGIN

static const void* kMosaicQtWindowRecordsKey = &kMosaicQtWindowRecordsKey;

@interface MosaicQtWindowSurfaceRecord : NSObject
@property(nonatomic, strong) MosaicMetalSurfaceView* surfaceView;
@property(nonatomic, assign) CGRect logicalFrame;
@property(nonatomic, assign) NSInteger zOrder;
@property(nonatomic, assign) BOOL visible;
@end

@implementation MosaicQtWindowSurfaceRecord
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
@end

@implementation MosaicGuestConsoleController (MosaicQtWindows)

+ (void)load {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        const SEL originalSelector = @selector(viewDidLayoutSubviews);
        const SEL replacementSelector = @selector(mosaic_qtViewDidLayoutSubviews);
        Method original = class_getInstanceMethod(self, originalSelector);
        Method replacement = class_getInstanceMethod(self, replacementSelector);
        if (original == NULL || replacement == NULL) return;

        // viewDidLayoutSubviews is commonly inherited from UIViewController.
        // Add our implementation directly to this class first; only exchange
        // implementations when the controller already owns an override.
        if (class_addMethod(self, originalSelector,
                            method_getImplementation(replacement),
                            method_getTypeEncoding(replacement))) {
            class_replaceMethod(self, replacementSelector,
                                method_getImplementation(original),
                                method_getTypeEncoding(original));
        } else {
            method_exchangeImplementations(original, replacement);
        }
    });
}

- (NSMutableDictionary<NSNumber*, MosaicQtWindowSurfaceRecord*>*)mosaic_qtWindowRecords {
    NSMutableDictionary* records = objc_getAssociatedObject(self, kMosaicQtWindowRecordsKey);
    if (records != nil) return records;
    records = [NSMutableDictionary dictionary];
    objc_setAssociatedObject(self, kMosaicQtWindowRecordsKey, records,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return records;
}

- (CGRect)mosaic_qtHostFrameForLogicalFrame:(CGRect)frame screenSize:(CGSize)screenSize {
    const CGSize bounds = self.guestCanvasView.bounds.size;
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

- (void)mosaic_layoutQtWindowSurfaces {
    if (self.guestLogicalSize.width <= 0.0 || self.guestLogicalSize.height <= 0.0) return;
    NSMutableDictionary<NSNumber*, MosaicQtWindowSurfaceRecord*>* records =
        [self mosaic_qtWindowRecords];
    for (MosaicQtWindowSurfaceRecord* record in records.allValues) {
        record.surfaceView.frame = [self mosaic_qtHostFrameForLogicalFrame:record.logicalFrame
                                                                 screenSize:self.guestLogicalSize];
        record.surfaceView.layer.zPosition = (CGFloat)record.zOrder;
        record.surfaceView.hidden = !record.visible;
    }
    if (records.count > 0) [self.guestCanvasView bringSubviewToFront:self.guestImageView];
}

- (void)mosaic_qtViewDidLayoutSubviews {
    // Calls the original/inherited implementation after the local hook above.
    [self mosaic_qtViewDidLayoutSubviews];
    [self mosaic_layoutQtWindowSurfaces];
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

    NSMutableDictionary<NSNumber*, MosaicQtWindowSurfaceRecord*>* records =
        [self mosaic_qtWindowRecords];
    NSNumber* key = @(windowID);
    MosaicQtWindowSurfaceRecord* record = records[key];

    if (!alive) {
        if (record != nil) {
            [record.surfaceView clearSurface];
            [record.surfaceView removeFromSuperview];
            [records removeObjectForKey:key];
        }
        return;
    }

    self.guestLogicalSize = CGSizeMake((CGFloat)screenWidth, (CGFloat)screenHeight);
    if (inputKey.length > 0) self.guestInputKey = inputKey;

    if (record == nil) {
        // A metadata-only record can precede the first backing-store/GL flush.
        // Delay view allocation until an IOSurface actually exists.
        if (surfaceID == 0 || surfaceWidth == 0 || surfaceHeight == 0) {
            [self mosaic_layoutQtWindowSurfaces];
            return;
        }
        record = [[MosaicQtWindowSurfaceRecord alloc] init];
        record.surfaceView = [[MosaicMetalSurfaceView alloc] initWithFrame:CGRectZero];
        record.surfaceView.userInteractionEnabled = NO;
        record.surfaceView.autoresizingMask = UIViewAutoresizingNone;
        [self.guestCanvasView addSubview:record.surfaceView];
        records[key] = record;
    }

    record.logicalFrame = CGRectMake((CGFloat)x, (CGFloat)y,
                                     (CGFloat)MAX(1, windowWidth),
                                     (CGFloat)MAX(1, windowHeight));
    record.zOrder = zOrder;
    record.visible = visible;

    self.consoleView.hidden = YES;
    self.guestSurfaceView.hidden = NO;
    [self.navigationController setNavigationBarHidden:YES animated:NO];
    self.guestCloseButton.hidden = NO;
    [self.activityView stopAnimating];

    // The legacy single-surface path must not compete with the Qt compositor.
    self.guestMetalView.hidden = YES;
    [self.guestMetalView clearSurface];
    self.guestImageView.image = nil;
    self.guestImageView.hidden = NO;

    [self mosaic_layoutQtWindowSurfaces];
    if (surfaceID != 0 && surfaceWidth != 0 && surfaceHeight != 0) {
        [record.surfaceView presentIOSurfaceWithID:surfaceID
                                            width:surfaceWidth
                                           height:surfaceHeight];
    }

    // Input remains one transparent full-screen overlay so Mosaic's existing
    // coordinate mapper sends screen-space coordinates back to the QPA. Keep
    // it above every per-window Metal layer while preserving Qt z-order below.
    [self.guestCanvasView bringSubviewToFront:self.guestImageView];
    if (!self.guestImageView.isFirstResponder) [self.guestImageView becomeFirstResponder];
}

- (void)mosaic_clearQtWindowSurfaces {
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf mosaic_clearQtWindowSurfaces]; });
        return;
    }
    NSMutableDictionary<NSNumber*, MosaicQtWindowSurfaceRecord*>* records =
        [self mosaic_qtWindowRecords];
    for (MosaicQtWindowSurfaceRecord* record in records.allValues) {
        [record.surfaceView clearSurface];
        [record.surfaceView removeFromSuperview];
    }
    [records removeAllObjects];
}

@end

NS_ASSUME_NONNULL_END
