/*
 * Mosaic — direct Dock visibility control.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: handles explicit Dock hide requests independently from the persistent
 *         auto-hide preference; an edge gesture still reveals the Dock.
 * Changelog:
 * - 2026-08-29: wire the Dock context-menu hide request into desktop chrome.
 */
#import "MosaicDesktopController.h"

#import "MosaicDesktopDockView.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMosaicReduceMotionKey = @"MOSAICReduceMotion";

@interface MosaicDesktopController (DockVisibilityPrivate)
@property(nonatomic, strong) MosaicDesktopDockView* dockView;
@property(nonatomic, assign) BOOL dockVisible;
@property(nonatomic, assign) NSUInteger dockVisibilityGeneration;
- (CGAffineTransform)hiddenDockTransform;
- (void)layoutDesktopIconGrid;
@end

@implementation MosaicDesktopController (DockVisibility)

- (void)desktopDockDidRequestHide:(MosaicDesktopDockView*)dock {
    if (dock == nil || dock != self.dockView || !self.dockVisible) return;

    self.dockVisibilityGeneration += 1;
    self.dockVisible = NO;
    BOOL reduceMotion = [NSUserDefaults.standardUserDefaults boolForKey:kMosaicReduceMotionKey];
    void (^changes)(void) = ^{
        self.dockView.transform = [self hiddenDockTransform];
        self.dockView.alpha = 0.0;
        self.dockView.userInteractionEnabled = NO;
        [self layoutDesktopIconGrid];
        [self.view layoutIfNeeded];
    };
    if (reduceMotion) {
        changes();
    } else {
        [UIView animateWithDuration:0.24
                              delay:0.0
                            options:UIViewAnimationOptionBeginFromCurrentState |
                                    UIViewAnimationOptionCurveEaseInOut
                         animations:changes
                         completion:nil];
    }
    [self.view setNeedsLayout];
}

@end

NS_ASSUME_NONNULL_END
