/*
 * Mosaic — native-feeling desktop fullscreen Spaces.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: presents an explicitly requested native fullscreen window without
 *         conflating ordinary desktop zoom/maximize with fullscreen state.
 * Changelog:
 * - 2026-09-01: track fullscreen ownership independently from desktop zoom.
 * - 2026-08-31: animate the window transform without synchronously snapshotting
 *               live Metal/Qt surfaces during AOT preparation.
 * - 2026-08-31: keep fullscreen windows on the current desktop.
 * - 2026-08-29: add full-display presentation, Space slide transitions and
 *               non-guest fullscreen Space ownership.
 * - 2026-08-29: expose touch-sized fullscreen chrome reveal for three-finger
 *               downward gestures.
 */
#import "MosaicSceneDesktopExperienceController.h"

#import "MosaicDesktopDockView.h"
#import "MosaicDesktopWindowView.h"
#import "MosaicFullscreenGestureCoordinator.h"
#import "MosaicWorkspaceCoordinator.h"

#import <objc/runtime.h>

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMosaicWorkspaceDidChangeSpaceNotification =
    @"dev.mosaic.workspace.did-change-space";
static NSString* const kMosaicReduceMotionKey = @"MOSAICReduceMotion";
static const void* kMosaicNativeFullscreenWindowKey = &kMosaicNativeFullscreenWindowKey;

static id _Nullable MOSAICSceneSafeValueForKey(id object, NSString* key) {
    @try {
        return [object valueForKey:key];
    } @catch (__unused NSException* exception) {
        return nil;
    }
}

static BOOL MOSAICWindowOwnsNativeFullscreen(MosaicDesktopWindowView* window) {
    return window != nil &&
        [objc_getAssociatedObject(window, kMosaicNativeFullscreenWindowKey) boolValue];
}

static void MOSAICSetWindowOwnsNativeFullscreen(MosaicDesktopWindowView* window, BOOL owns) {
    if (window == nil) return;
    objc_setAssociatedObject(window, kMosaicNativeFullscreenWindowKey, @(owns),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

static CGRect MOSAICFullscreenFrameForView(UIView* view) {
    if (view == nil || CGRectIsEmpty(view.bounds)) return CGRectZero;
    return view.bounds;
}

static CGAffineTransform MOSAICTransformFromFrameToFrame(CGRect fromFrame, CGRect toFrame) {
    if (CGRectIsEmpty(fromFrame) || CGRectIsEmpty(toFrame)) return CGAffineTransformIdentity;
    const CGFloat scaleX = CGRectGetWidth(fromFrame) / CGRectGetWidth(toFrame);
    const CGFloat scaleY = CGRectGetHeight(fromFrame) / CGRectGetHeight(toFrame);
    const CGFloat translateX = CGRectGetMidX(fromFrame) - CGRectGetMidX(toFrame);
    const CGFloat translateY = CGRectGetMidY(fromFrame) - CGRectGetMidY(toFrame);
    return CGAffineTransformMake(scaleX, 0.0, 0.0, scaleY, translateX, translateY);
}

@interface MosaicDesktopWindowView (MosaicNativeFullscreenPresentation)
- (void)mosaic_setFullscreenPresentation:(BOOL)fullscreen;
- (void)mosaic_revealFullscreenChromeForTouch;
@end

@interface MosaicSceneDesktopExperienceController (NativeFullscreenPrivate)
- (void)mosaic_updateChromeForCurrentSpace;
@end

@implementation MosaicSceneDesktopExperienceController (NativeFullscreen)

- (MosaicWorkspaceCoordinator*)mosaic_workspaceCoordinator {
    id coordinator = MOSAICSceneSafeValueForKey(self, @"workspaceCoordinator");
    return [coordinator isKindOfClass:MosaicWorkspaceCoordinator.class]
        ? coordinator : nil;
}

- (void)mosaic_installNativeFullscreenPresentation {
    MosaicWorkspaceCoordinator* workspace = [self mosaic_workspaceCoordinator];
    if (workspace != nil) {
        [NSNotificationCenter.defaultCenter addObserver:self
                                               selector:@selector(mosaic_workspaceDidChangeSpace:)
                                                   name:kMosaicWorkspaceDidChangeSpaceNotification
                                                 object:workspace];
    }
    [self mosaic_updateChromeForCurrentSpace];
}

- (void)mosaic_layoutNativeFullscreenWindows {
    MosaicWorkspaceCoordinator* workspace = [self mosaic_workspaceCoordinator];
    if (workspace == nil) return;
    NSString* currentID = [NSString stringWithFormat:@"space.%ld",
                            (long)workspace.currentSpaceIndex];
    for (UIView* candidate in self.view.subviews) {
        if (![candidate isKindOfClass:MosaicDesktopWindowView.class]) continue;
        MosaicDesktopWindowView* window = (MosaicDesktopWindowView*)candidate;
        if (![window.spaceIdentifier isEqualToString:currentID] ||
            !MOSAICWindowOwnsNativeFullscreen(window) || window.isMinimized) {
            continue;
        }
        [window mosaic_setFullscreenPresentation:YES];
        window.frame = MOSAICFullscreenFrameForView(self.view);
    }
    [self mosaic_updateChromeForCurrentSpace];
}

- (BOOL)mosaic_hasActiveNativeFullscreenWindow {
    MosaicWorkspaceCoordinator* workspace = [self mosaic_workspaceCoordinator];
    if (workspace == nil) return NO;
    NSString* currentID = [NSString stringWithFormat:@"space.%ld",
                            (long)workspace.currentSpaceIndex];
    for (UIView* candidate in self.view.subviews) {
        if (![candidate isKindOfClass:MosaicDesktopWindowView.class]) continue;
        MosaicDesktopWindowView* window = (MosaicDesktopWindowView*)candidate;
        if ([window.spaceIdentifier isEqualToString:currentID] &&
            MOSAICWindowOwnsNativeFullscreen(window) &&
            !window.isMinimized && !window.hidden) return YES;
    }
    return NO;
}

- (void)mosaic_workspaceDidChangeSpace:(NSNotification*)notification {
    (void)notification;
    [self mosaic_updateChromeForCurrentSpace];
}

- (void)mosaic_updateChromeForCurrentSpace {
    MosaicWorkspaceCoordinator* workspace = [self mosaic_workspaceCoordinator];
    if (workspace == nil) return;
    NSString* currentID = [NSString stringWithFormat:@"space.%ld",
                            (long)workspace.currentSpaceIndex];
    BOOL dedicatedFullscreen = NO;
    for (UIView* candidate in self.view.subviews) {
        if (![candidate isKindOfClass:MosaicDesktopWindowView.class]) continue;
        MosaicDesktopWindowView* window = (MosaicDesktopWindowView*)candidate;
        if ([window.spaceIdentifier isEqualToString:currentID] &&
            MOSAICWindowOwnsNativeFullscreen(window) && !window.isMinimized) {
            dedicatedFullscreen = YES;
            break;
        }
    }

    UIView* menuBar = MOSAICSceneSafeValueForKey(self, @"menuBar");
    UIView* dockView = MOSAICSceneSafeValueForKey(self, @"dockView");
    UIView* guestMenuStrip = MOSAICSceneSafeValueForKey(self, @"guestMenuStrip");
    UIStackView* guestMenuStack = MOSAICSceneSafeValueForKey(self, @"guestMenuStack");

    if ([menuBar isKindOfClass:UIView.class]) menuBar.hidden = dedicatedFullscreen;
    if ([dockView isKindOfClass:UIView.class]) dockView.hidden = dedicatedFullscreen;
    UIView* desktopIconGrid = MOSAICSceneSafeValueForKey(self, @"desktopIconGrid");
    if ([desktopIconGrid isKindOfClass:UIView.class]) desktopIconGrid.hidden = dedicatedFullscreen;
    if ([guestMenuStrip isKindOfClass:UIView.class]) {
        if (dedicatedFullscreen) {
            guestMenuStrip.hidden = YES;
        } else {
            BOOL hasGuestMenus = [guestMenuStack isKindOfClass:UIStackView.class] &&
                                 guestMenuStack.arrangedSubviews.count > 0;
            guestMenuStrip.hidden = !hasGuestMenus;
            if (hasGuestMenus) guestMenuStrip.alpha = 1.0;
        }
    }
}

- (BOOL)mosaic_revealFullscreenChromeForTouch {
    MosaicWorkspaceCoordinator* workspace = [self mosaic_workspaceCoordinator];
    if (workspace == nil) return NO;

    NSString* currentID = [NSString stringWithFormat:@"space.%ld",
                            (long)workspace.currentSpaceIndex];
    for (UIView* candidate in self.view.subviews) {
        if (![candidate isKindOfClass:MosaicDesktopWindowView.class]) continue;
        MosaicDesktopWindowView* window = (MosaicDesktopWindowView*)candidate;
        if (![window.spaceIdentifier isEqualToString:currentID] ||
            !MOSAICWindowOwnsNativeFullscreen(window) || window.isMinimized) {
            continue;
        }
        [window mosaic_revealFullscreenChromeForTouch];
        return YES;
    }
    return NO;
}

- (void)mosaic_finishNativeFullscreenTransitionForWindow:(MosaicDesktopWindowView*)window
                                                 entering:(BOOL)entering
                                             initialFrame:(CGRect)initialFrame {
    if (window == nil) return;
    MosaicWorkspaceCoordinator* workspace = [self mosaic_workspaceCoordinator];
    if (workspace == nil) return;

    MOSAICSetWindowOwnsNativeFullscreen(window, entering);
    if (entering) {
        [window mosaic_setFullscreenPresentation:YES];
        window.frame = MOSAICFullscreenFrameForView(self.view);
        [workspace applyCurrentSpaceVisibility];
        [workspace persistWindowState];
        [self mosaic_updateChromeForCurrentSpace];
        [self setNeedsStatusBarAppearanceUpdate];
        [self setNeedsUpdateOfHomeIndicatorAutoHidden];
        [self setNeedsUpdateOfScreenEdgesDeferringSystemGestures];
    } else {
        [window mosaic_setFullscreenPresentation:NO];
        [workspace persistWindowState];
        [self mosaic_updateChromeForCurrentSpace];
        [self setNeedsStatusBarAppearanceUpdate];
        [self setNeedsUpdateOfHomeIndicatorAutoHidden];
        [self setNeedsUpdateOfScreenEdgesDeferringSystemGestures];
    }

    // Animate only the synthetic window. Capturing the whole view hierarchy
    // with snapshotViewAfterScreenUpdates:YES can synchronously wait for a live
    // CAMetalLayer while Qt/AOT is still publishing frames, starving UIKit's
    // main thread even though Core Animation keeps the spinner moving.
    const CGAffineTransform startTransform =
        MOSAICTransformFromFrameToFrame(initialFrame, window.frame);
    if ([NSUserDefaults.standardUserDefaults boolForKey:kMosaicReduceMotionKey] ||
        CGAffineTransformIsIdentity(startTransform)) {
        window.transform = CGAffineTransformIdentity;
        return;
    }
    window.transform = startTransform;
    [UIView animateWithDuration:0.24
                          delay:0.0
                        options:UIViewAnimationOptionBeginFromCurrentState |
                                UIViewAnimationOptionAllowUserInteraction |
                                UIViewAnimationOptionCurveEaseInOut
                     animations:^{ window.transform = CGAffineTransformIdentity; }
                     completion:nil];
}

@end

NS_ASSUME_NONNULL_END