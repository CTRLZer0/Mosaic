/*
 * Mosaic — Qt QPA window adapter.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: maps Qt/QPA top-level window metadata onto Mosaic's protocol-neutral
 *         guest window compositor. The underlying compositor is shared with
 *         Android and future runtimes so the FreeCAD-validated presentation
 *         path remains authoritative.
 * Changelog:
 * - 2026-08-31: route Qt through MosaicGuestWindowCompositor.
 * - 2026-08-30: scope the layout hook to MosaicGuestConsoleController.
 * - 2026-08-30: relayout every window after host geometry changes.
 */
#import "MosaicGuestConsoleController.h"

#import "MosaicGuestWindowCompositor.h"
#import "MosaicMetalSurfaceView.h"

#import <objc/runtime.h>

NS_ASSUME_NONNULL_BEGIN

static const void* kMosaicGuestWindowCompositorKey = &kMosaicGuestWindowCompositorKey;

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
        const SEL replacementSelector = @selector(mosaic_guestWindowViewDidLayoutSubviews);
        Method original = class_getInstanceMethod(self, originalSelector);
        Method replacement = class_getInstanceMethod(self, replacementSelector);
        if (original == NULL || replacement == NULL) return;

        // viewDidLayoutSubviews is commonly inherited from UIViewController.
        // Scope the hook to the guest controller instead of mutating UIKit.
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

    // Metadata can arrive before a window publishes its first backing store.
    // Preserve the old behavior: do not switch away from console UI until the
    // compositor owns at least one real IOSurface-backed window.
    if (!compositor.hasWindows) return;

    self.consoleView.hidden = YES;
    self.guestSurfaceView.hidden = NO;
    [self.navigationController setNavigationBarHidden:YES animated:NO];
    self.guestCloseButton.hidden = NO;
    [self.activityView stopAnimating];

    // The legacy single-surface path must never compete with per-window guest
    // composition. Qt and Android both use this same authoritative backend.
    self.guestMetalView.hidden = YES;
    [self.guestMetalView clearSurface];
    self.guestImageView.image = nil;
    self.guestImageView.hidden = NO;
    [compositor layoutSurfaces];
    if (!self.guestImageView.isFirstResponder) [self.guestImageView becomeFirstResponder];
}

- (void)mosaic_clearQtWindowSurfaces {
    [[self mosaic_guestWindowCompositor] clearSurfaces];
}

@end

NS_ASSUME_NONNULL_END
