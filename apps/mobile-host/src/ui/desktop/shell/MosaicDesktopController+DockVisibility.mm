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
- (MosaicDesktopDockView*)dockView;
- (BOOL)dockVisible;
- (void)setDockVisible:(BOOL)visible;
- (NSUInteger)dockVisibilityGeneration;
- (void)setDockVisibilityGeneration:(NSUInteger)generation;
- (CGAffineTransform)hiddenDockTransform;
- (void)layoutDesktopIconGrid;
@end

@implementation MosaicDesktopController (DockVisibility)

- (void)desktopDockDidRequestHide:(MosaicDesktopDockView*)dock {
    MosaicDesktopDockView* liveDock = [self dockView];
    if (dock == nil || dock != liveDock || ![self dockVisible]) return;

    [self setDockVisibilityGeneration:[self dockVisibilityGeneration] + 1];
    [self setDockVisible:NO];
    BOOL reduceMotion = [NSUserDefaults.standardUserDefaults boolForKey:kMosaicReduceMotionKey];
    void (^changes)(void) = ^{
        liveDock.transform = [self hiddenDockTransform];
        liveDock.alpha = 0.0;
        liveDock.userInteractionEnabled = NO;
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
