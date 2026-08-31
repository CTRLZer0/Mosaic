/*
 * Mosaic — shared multi-window guest surface presentation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: presents each guest top-level as an independent IOSurface-backed
 * Metal view, preserving identity, geometry, visibility and stacking. The
 * backend originated in MosaicQtQPA/FreeCAD work but is intentionally guest-
 * agnostic so native UIKit and future window producers reuse the same host
 * compositor instead of maintaining parallel presentation paths.
 *
 * Changelog:
 * - 2026-08-31 — promote the proven Qt per-window compositor to a shared guest-window backend.
 * - 2026-08-30 — scope the layout hook to MosaicGuestConsoleController without mutating UIViewController.
 * - 2026-08-30 — relayout every guest window after host bounds/split-view/orientation changes.
 */
#import "MosaicGuestConsoleController.h"

#import "MosaicMetalSurfaceView.h"

#import <objc/runtime.h>

NS_ASSUME_NONNULL_BEGIN

static const void* kMosaicGuestWindowRecordsKey = &kMosaicGuestWindowRecordsKey;

@interface MosaicGuestWindowSurfaceRecord : NSObject
@property(nonatomic, strong) MosaicMetalSurfaceView* surfaceView;
@property(nonatomic, assign) CGRect logicalFrame;
@property(nonatomic, assign) NSInteger zOrder;
@property(nonatomic, assign) BOOL visible;
@end

@implementation MosaicGuestWindowSurfaceRecord
@end

@interface MosaicGuestConsoleController (MosaicWindowSurfacesPrivate)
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
        const SEL replacementSelector = @selector(mosaic_windowSurfaceViewDidLayoutSubviews);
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

- (NSMutableDictionary<NSNumber*, MosaicGuestWindowSurfaceRecord*>*)mosaic_windowSurfaceRecords {
    NSMutableDictionary* records = objc_getAssociatedObject(self, kMosaicGuestWindowRecordsKey);
    if (records != nil) return records;
    records = [NSMutableDictionary dictionary];
    objc_setAssociatedObject(self, kMosaicGuestWindowRecordsKey, records,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return records;
}

- (CGRect)mosaic_windowHostFrameForLogicalFrame:(CGRect)frame screenSize:(CGSize)screenSize {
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

- (void)mosaic_layoutGuestWindowSurfaces {
    if (self.guestLogicalSize.width <= 0.0 || self.guestLogicalSize.height <= 0.0) return;
    NSMutableDictionary<NSNumber*, MosaicGuestWindowSurfaceRecord*>* records =
        [self mosaic_windowSurfaceRecords];
    for (MosaicGuestWindowSurfaceRecord* record in records.allValues) {
        record.surfaceView.frame = [self mosaic_windowHostFrameForLogicalFrame:record.logicalFrame
                                                                     screenSize:self.guestLogicalSize];
        record.surfaceView.layer.zPosition = (CGFloat)record.zOrder;
        record.surfaceView.hidden = !record.visible;
    }
    if (records.count > 0) [self.guestCanvasView bringSubviewToFront:self.guestImageView];
}

- (void)mosaic_windowSurfaceViewDidLayoutSubviews {
    // Calls the original/inherited implementation after the local hook above.
    [self mosaic_windowSurfaceViewDidLayoutSubviews];
    [self mosaic_layoutGuestWindowSurfaces];
}

- (void)mosaic_presentGuestWindowSurfaceWithID:(uint32_t)surfaceID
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
            [weakSelf mosaic_presentGuestWindowSurfaceWithID:surfaceID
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

    NSMutableDictionary<NSNumber*, MosaicGuestWindowSurfaceRecord*>* records =
        [self mosaic_windowSurfaceRecords];
    NSNumber* key = @(windowID);
    MosaicGuestWindowSurfaceRecord* record = records[key];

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
        // Metadata can precede the first backing-store/GL/UIKit flush. Delay
        // Metal view allocation until an IOSurface actually exists.
        if (surfaceID == 0 || surfaceWidth == 0 || surfaceHeight == 0) {
            [self mosaic_layoutGuestWindowSurfaces];
            return;
        }
        record = [[MosaicGuestWindowSurfaceRecord alloc] init];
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

    // The legacy single-surface path must never compete with the authoritative
    // per-window compositor. FreeCAD proved that collapsing top-levels into one
    // surface breaks real application lifecycle/geometry semantics; native
    // UIKit guests therefore enter this same path.
    self.guestMetalView.hidden = YES;
    [self.guestMetalView clearSurface];
    self.guestImageView.image = nil;
    self.guestImageView.hidden = NO;

    [self mosaic_layoutGuestWindowSurfaces];
    if (surfaceID != 0 && surfaceWidth != 0 && surfaceHeight != 0) {
        [record.surfaceView presentIOSurfaceWithID:surfaceID
                                            width:surfaceWidth
                                           height:surfaceHeight];
    }

    // Input remains one transparent full-screen overlay. Guest-side window
    // backends hit-test the shared screen-space coordinates against their own
    // authoritative top-level stack.
    [self.guestCanvasView bringSubviewToFront:self.guestImageView];
    if (!self.guestImageView.isFirstResponder) [self.guestImageView becomeFirstResponder];
}

// Legacy selector retained because the live-console parser and older Qt QPA
// builds already target it. It is now only an adapter into the shared backend.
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
    [self mosaic_presentGuestWindowSurfaceWithID:surfaceID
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
}

- (void)mosaic_clearGuestWindowSurfaces {
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf mosaic_clearGuestWindowSurfaces]; });
        return;
    }
    NSMutableDictionary<NSNumber*, MosaicGuestWindowSurfaceRecord*>* records =
        [self mosaic_windowSurfaceRecords];
    for (MosaicGuestWindowSurfaceRecord* record in records.allValues) {
        [record.surfaceView clearSurface];
        [record.surfaceView removeFromSuperview];
    }
    [records removeAllObjects];
}

- (void)mosaic_clearQtWindowSurfaces {
    [self mosaic_clearGuestWindowSurfaces];
}

@end

NS_ASSUME_NONNULL_END
