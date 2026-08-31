/*
 * Mosaic — generic guest window host adapter implementation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: controller presentation ownership for protocol-neutral guest windows.
 *         Qt, Android and future runtime providers all terminate here before
 *         reaching MosaicGuestWindowCompositor.
 * Changelog:
 * - 2026-08-31: route SurfaceSlot paths through the same guest-window presentation state.
 * - 2026-08-31: extract the FreeCAD-validated controller path from Qt.
 */
#import "MosaicGuestConsoleController+GuestWindows.h"

#import "MosaicGuestWindowCompositor.h"
#import "MosaicMetalSurfaceView.h"

#import <objc/runtime.h>

NS_ASSUME_NONNULL_BEGIN

static const void* kMosaicGuestWindowCompositorKey = &kMosaicGuestWindowCompositorKey;

@interface MosaicGuestConsoleController (MosaicGuestWindowsPrivate)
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

@implementation MosaicGuestConsoleController (GuestWindows)

+ (void)load {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        const SEL originalSelector = @selector(viewDidLayoutSubviews);
        const SEL replacementSelector = @selector(mosaic_guestWindowViewDidLayoutSubviews);
        Method original = class_getInstanceMethod(self, originalSelector);
        Method replacement = class_getInstanceMethod(self, replacementSelector);
        if (original == NULL || replacement == NULL) return;

        // viewDidLayoutSubviews is commonly inherited from UIViewController.
        // Scope the hook to MosaicGuestConsoleController and keep the compositor
        // unaware of UIKit controller lifecycle details.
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

- (MosaicGuestWindowCompositor*)mosaic_guestWindowCompositor {
    MosaicGuestWindowCompositor* compositor = objc_getAssociatedObject(
        self, kMosaicGuestWindowCompositorKey);
    if (compositor != nil) return compositor;

    compositor = [[MosaicGuestWindowCompositor alloc]
        initWithCanvasView:self.guestCanvasView
          inputOverlayView:self.guestImageView];
    objc_setAssociatedObject(self, kMosaicGuestWindowCompositorKey, compositor,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return compositor;
}

- (void)mosaic_guestWindowViewDidLayoutSubviews {
    // Calls the original/inherited implementation after the local hook above.
    [self mosaic_guestWindowViewDidLayoutSubviews];
    [[self mosaic_guestWindowCompositor] layoutSurfaces];
}

- (void)mosaic_activateGuestWindowPresentationIfReady {
    MosaicGuestWindowCompositor* compositor = [self mosaic_guestWindowCompositor];
    if (!compositor.hasWindows) return;

    self.consoleView.hidden = YES;
    self.guestSurfaceView.hidden = NO;
    [self.navigationController setNavigationBarHidden:YES animated:NO];
    self.guestCloseButton.hidden = NO;
    [self.activityView stopAnimating];

    // The legacy single-surface path must never compete with per-window guest
    // composition. Every runtime provider shares this same authoritative path.
    self.guestMetalView.hidden = YES;
    [self.guestMetalView clearSurface];
    self.guestImageView.image = nil;
    self.guestImageView.hidden = NO;
    [compositor layoutSurfaces];
    if (!self.guestImageView.isFirstResponder) [self.guestImageView becomeFirstResponder];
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

    MosaicGuestWindowCompositor* compositor = [self mosaic_guestWindowCompositor];
    const CGSize logicalScreenSize = CGSizeMake((CGFloat)screenWidth, (CGFloat)screenHeight);
    [compositor presentSurfaceWithID:surfaceID
                               width:surfaceWidth
                              height:surfaceHeight
                            windowID:windowID
                        logicalFrame:CGRectMake((CGFloat)x, (CGFloat)y,
                                                (CGFloat)MAX(1, windowWidth),
                                                (CGFloat)MAX(1, windowHeight))
                              zOrder:zOrder
                             visible:visible
                               alive:alive
                   logicalScreenSize:logicalScreenSize];

    if (!alive) return;
    self.guestLogicalSize = logicalScreenSize;
    if (inputKey.length > 0) self.guestInputKey = inputKey;
    [self mosaic_activateGuestWindowPresentationIfReady];
}

- (void)mosaic_presentGuestSurfaceSlotAtPath:(NSString*)path {
    if (!NSThread.isMainThread) {
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{
            [weakSelf mosaic_presentGuestSurfaceSlotAtPath:path];
        });
        return;
    }
    if (path.length == 0) return;
    MosaicGuestWindowCompositor* compositor = [self mosaic_guestWindowCompositor];
    [compositor presentSurfaceSlotAtPath:path];
    [self mosaic_activateGuestWindowPresentationIfReady];
}

- (void)mosaic_clearGuestWindowSurfaces {
    [[self mosaic_guestWindowCompositor] clearSurfaces];
}

@end

NS_ASSUME_NONNULL_END
