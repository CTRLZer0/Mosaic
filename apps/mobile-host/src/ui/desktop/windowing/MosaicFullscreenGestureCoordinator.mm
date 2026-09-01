/*
 * Mosaic — fullscreen/workspace gesture coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: three-finger workspace paging, edge-driven fullscreen-app switching,
 *         and Mission Control/show-desktop routing.
 * Changelog:
 * - 2026-09-01: restore horizontal three-finger workspace paging while retaining edge app switching.
 * - 2026-08-31: recognize one-finger left/right edge swipes so iPadOS cannot
 *               swallow the three-finger system gesture, and include zoomed
 *               guests that the workspace currently hides on another Space.
 * - 2026-08-31: remove all horizontal desktop/Space routing.
 * - 2026-08-31: restore same-desktop fullscreen app switching before workspace paging.
 * - 2026-08-29: route horizontal paging to dedicated fullscreen Spaces when available.
 * - 2026-08-28: add vertical workspace gesture routing.
 * - 2026-08-28: register the three-finger conflict with Accessibility Zoom.
 * - 2026-08-28: harden direction locking, cancellation and velocity completion.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicFullscreenGestureCoordinator.h"

#import "MosaicDesktopWindowView.h"
#import "MosaicLibrary.h"

#include <cmath>

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMosaicReduceMotionKey = @"MOSAICReduceMotion";
static const CGFloat kDirectionLockDistance = 10.0;
static const CGFloat kCompletionDistanceFraction = 0.18;
static const CGFloat kCompletionVelocity = 720.0;
static const CGFloat kHorizontalDominance = 1.15;
static const CGFloat kVerticalDistance = 72.0;
static const CGFloat kVerticalVelocity = 620.0;
static const CGFloat kEdgeActivationInset = 44.0;

@interface MosaicFullscreenGestureCoordinator () <UIGestureRecognizerDelegate>
@property(nonatomic, weak) UIViewController* hostController;
@property(nonatomic, strong) UIPanGestureRecognizer* panGesture;
@property(nonatomic, strong) UIPanGestureRecognizer* edgePanGesture;
@property(nonatomic, strong) NSArray<MosaicDesktopWindowView*>* gestureWindows;
@property(nonatomic, weak, nullable) MosaicDesktopWindowView* currentWindow;
@property(nonatomic, weak, nullable) MosaicDesktopWindowView* targetWindow;
@property(nonatomic, assign) NSInteger targetStep;
@property(nonatomic, assign) BOOL targetPrepared;
@property(nonatomic, assign) BOOL targetOriginallyHidden;
@property(nonatomic, assign) BOOL targetOriginallyWorkspaceHidden;
@property(nonatomic, copy, nullable) NSString* targetOriginalSpace;
@property(nonatomic, assign) CGRect targetOriginalFrame;
@end

@implementation MosaicFullscreenGestureCoordinator

- (instancetype)initWithHostController:(UIViewController*)hostController {
    self = [super init];
    if (!self) return nil;

    _hostController = hostController;
    [hostController loadViewIfNeeded];

    static dispatch_once_t zoomConflictToken;
    dispatch_once(&zoomConflictToken, ^{
        UIAccessibilityRegisterGestureConflictWithZoom();
    });

    _panGesture = [[UIPanGestureRecognizer alloc] initWithTarget:self
                                                         action:@selector(handleFullscreenPan:)];
    _panGesture.minimumNumberOfTouches = 3;
    _panGesture.maximumNumberOfTouches = 3;
    _panGesture.cancelsTouchesInView = YES;
    _panGesture.delaysTouchesBegan = NO;
    _panGesture.delaysTouchesEnded = NO;
    _panGesture.delegate = self;
    _panGesture.allowedTouchTypes = @[
        @(UITouchTypeDirect),
        @(UITouchTypeIndirectPointer),
    ];
    [hostController.view addGestureRecognizer:_panGesture];

    // iPadOS may claim the three-finger trackpad/touch swipe. Fullscreen already
    // defers the system edge gestures, so a one-finger (or pointer) drag from
    // the left/right edge remains the reliable direct fullscreen-app switcher.
    _edgePanGesture = [[UIPanGestureRecognizer alloc] initWithTarget:self
                                                             action:@selector(handleFullscreenPan:)];
    _edgePanGesture.minimumNumberOfTouches = 1;
    _edgePanGesture.maximumNumberOfTouches = 1;
    _edgePanGesture.cancelsTouchesInView = YES;
    _edgePanGesture.delaysTouchesBegan = NO;
    _edgePanGesture.delaysTouchesEnded = NO;
    _edgePanGesture.delegate = self;
    _edgePanGesture.allowedTouchTypes = @[
        @(UITouchTypeDirect),
        @(UITouchTypeIndirectPointer),
    ];
    [hostController.view addGestureRecognizer:_edgePanGesture];
    return self;
}

#pragma mark - Window discovery

- (BOOL)isEligibleFullscreenGuestWindow:(UIView*)view includeHidden:(BOOL)includeHidden {
    if (![view isKindOfClass:MosaicDesktopWindowView.class]) return NO;
    MosaicDesktopWindowView* window = (MosaicDesktopWindowView*)view;
    if (window.representedEntryID.length == 0 || !window.isZoomed || window.isMinimized) {
        return NO;
    }
    if (!includeHidden && (window.hidden || window.isWorkspaceHidden || window.alpha <= 0.01)) {
        return NO;
    }
    return YES;
}

- (NSArray<MosaicDesktopWindowView*>*)fullscreenGuestWindows {
    UIView* desktop = self.hostController.view;
    if (desktop == nil) return @[];

    NSMutableDictionary<NSString*, MosaicDesktopWindowView*>* topWindowByEntry =
        [NSMutableDictionary dictionary];
    for (UIView* view in [desktop.subviews reverseObjectEnumerator]) {
        if (![self isEligibleFullscreenGuestWindow:view includeHidden:YES]) continue;
        MosaicDesktopWindowView* window = (MosaicDesktopWindowView*)view;
        if (topWindowByEntry[window.representedEntryID] == nil) {
            topWindowByEntry[window.representedEntryID] = window;
        }
    }

    NSArray<MOSAICLibraryEntry*>* apps = MOSAICLibraryManager.sharedManager.apps;
    NSMutableDictionary<NSString*, NSNumber*>* rankByEntry = [NSMutableDictionary dictionary];
    [apps enumerateObjectsUsingBlock:^(MOSAICLibraryEntry* entry, NSUInteger index, BOOL* stop) {
        (void)stop;
        if (entry.entryID.length > 0) rankByEntry[entry.entryID] = @(index);
    }];

    NSArray<MosaicDesktopWindowView*>* windows = topWindowByEntry.allValues;
    return [windows sortedArrayUsingComparator:^NSComparisonResult(
        MosaicDesktopWindowView* left, MosaicDesktopWindowView* right) {
        NSNumber* leftRank = rankByEntry[left.representedEntryID];
        NSNumber* rightRank = rankByEntry[right.representedEntryID];
        if (leftRank != nil || rightRank != nil) {
            if (leftRank == nil) return NSOrderedDescending;
            if (rightRank == nil) return NSOrderedAscending;
            if (leftRank.unsignedIntegerValue < rightRank.unsignedIntegerValue) return NSOrderedAscending;
            if (leftRank.unsignedIntegerValue > rightRank.unsignedIntegerValue) return NSOrderedDescending;
        }
        return [left.representedEntryID compare:right.representedEntryID];
    }];
}

- (nullable MosaicDesktopWindowView*)topmostFullscreenGuestWindow {
    UIView* desktop = self.hostController.view;
    for (UIView* view in [desktop.subviews reverseObjectEnumerator]) {
        if ([self isEligibleFullscreenGuestWindow:view includeHidden:NO]) {
            return (MosaicDesktopWindowView*)view;
        }
    }
    return nil;
}

#pragma mark - Gesture state

- (void)beginGesture {
    self.gestureWindows = [self fullscreenGuestWindows];
    self.currentWindow = [self topmostFullscreenGuestWindow];
    [self restoreTargetPresentation];
    self.targetWindow = nil;
    self.targetStep = 0;
    for (MosaicDesktopWindowView* window in self.gestureWindows) {
        if (window == self.currentWindow || !window.hidden) {
            window.transform = CGAffineTransformIdentity;
        }
    }
}

- (void)restoreTargetPresentation {
    MosaicDesktopWindowView* target = self.targetWindow;
    if (target == nil || !self.targetPrepared) {
        self.targetPrepared = NO;
        return;
    }
    target.transform = CGAffineTransformIdentity;
    target.hidden = self.targetOriginallyHidden;
    target.workspaceHidden = self.targetOriginallyWorkspaceHidden;
    if (self.targetOriginalSpace.length > 0) {
        target.spaceIdentifier = self.targetOriginalSpace;
    }
    if (!CGRectIsEmpty(self.targetOriginalFrame)) {
        target.frame = self.targetOriginalFrame;
    }
    self.targetPrepared = NO;
}

- (void)prepareTargetPresentation:(MosaicDesktopWindowView*)target {
    if (target == nil || target == self.currentWindow) return;
    if (self.targetPrepared && self.targetWindow == target) return;

    [self restoreTargetPresentation];
    self.targetOriginallyHidden = target.hidden;
    self.targetOriginallyWorkspaceHidden = target.isWorkspaceHidden;
    self.targetOriginalSpace = [target.spaceIdentifier copy];
    self.targetOriginalFrame = target.frame;
    self.targetPrepared = YES;

    MosaicDesktopWindowView* current = self.currentWindow;
    UIView* desktop = self.hostController.view;
    target.hidden = NO;
    target.workspaceHidden = NO;
    target.alpha = 1.0;
    if (current.spaceIdentifier.length > 0) {
        target.spaceIdentifier = current.spaceIdentifier;
    }
    if (desktop != nil && !CGRectIsEmpty(desktop.bounds)) {
        target.frame = desktop.bounds;
    } else if (current != nil) {
        target.frame = current.frame;
    }
}

- (void)clearGestureState {
    self.gestureWindows = @[];
    self.currentWindow = nil;
    self.targetWindow = nil;
    self.targetStep = 0;
    self.targetPrepared = NO;
    self.targetOriginalSpace = nil;
    self.targetOriginalFrame = CGRectZero;
}

- (nullable MosaicDesktopWindowView*)targetWindowForStep:(NSInteger)step {
    MosaicDesktopWindowView* current = self.currentWindow;
    NSArray<MosaicDesktopWindowView*>* windows = self.gestureWindows;
    if (current == nil || windows.count < 2 || step == 0) return nil;

    NSUInteger currentIndex = [windows indexOfObjectIdenticalTo:current];
    if (currentIndex == NSNotFound) return nil;
    NSInteger count = (NSInteger)windows.count;
    NSInteger targetIndex = ((NSInteger)currentIndex + step) % count;
    if (targetIndex < 0) targetIndex += count;
    return windows[(NSUInteger)targetIndex];
}

- (void)selectTargetForHorizontalTranslation:(CGFloat)translationX {
    if (std::fabs(translationX) < kDirectionLockDistance) return;
    NSInteger step = translationX < 0.0 ? 1 : -1;
    if (self.targetStep == step && self.targetWindow != nil) return;

    [self restoreTargetPresentation];
    self.targetStep = step;
    self.targetWindow = [self targetWindowForStep:step];
    MosaicDesktopWindowView* current = self.currentWindow;
    MosaicDesktopWindowView* target = self.targetWindow;
    [self prepareTargetPresentation:target];
    if (current != nil && target != nil && current.superview == target.superview) {
        [current.superview insertSubview:target belowSubview:current];
    }
}

- (void)updateInteractiveTransitionWithTranslation:(CGPoint)translation {
    // Direct fullscreen-app switching remains available to the edge gesture.
    // Three-finger horizontal motion is routed to Workspace when its handler is
    // installed, so it never temporarily moves a window out of its Space.
    MosaicDesktopWindowView* current = self.currentWindow;
    if (current == nil || self.gestureWindows.count < 2) return;
    if (std::fabs(translation.x) <= std::fabs(translation.y) * kHorizontalDominance) return;

    [self selectTargetForHorizontalTranslation:translation.x];
    MosaicDesktopWindowView* target = self.targetWindow;
    if (target == nil) return;

    CGFloat width = MAX(1.0, CGRectGetWidth(current.bounds));
    CGFloat x = MIN(MAX(translation.x, -width), width);
    CGFloat incomingOffset = self.targetStep > 0 ? width : -width;
    current.transform = CGAffineTransformMakeTranslation(x, 0.0);
    target.transform = CGAffineTransformMakeTranslation(x + incomingOffset, 0.0);
}

- (void)finishInteractiveTransition:(BOOL)complete {
    MosaicDesktopWindowView* current = self.currentWindow;
    MosaicDesktopWindowView* target = self.targetWindow;
    if (current == nil) {
        [self restoreTargetPresentation];
        [self clearGestureState];
        return;
    }
    if (target == nil) {
        current.transform = CGAffineTransformIdentity;
        [self restoreTargetPresentation];
        [self clearGestureState];
        return;
    }

    BOOL reduceMotion = [NSUserDefaults.standardUserDefaults boolForKey:kMosaicReduceMotionKey];
    CGFloat width = MAX(1.0, CGRectGetWidth(current.bounds));
    CGFloat exitX = self.targetStep > 0 ? -width : width;

    void (^finishFocus)(void) = ^{
        current.transform = CGAffineTransformIdentity;
        target.transform = CGAffineTransformIdentity;
        if (complete) {
            self.targetPrepared = NO;
            id<MosaicDesktopWindowViewDelegate> delegate = target.delegate;
            [delegate desktopWindowDidRequestFocus:target];
            UISelectionFeedbackGenerator* feedback = [[UISelectionFeedbackGenerator alloc] init];
            [feedback selectionChanged];
        } else {
            [self restoreTargetPresentation];
        }
        [self clearGestureState];
    };

    if (reduceMotion) {
        finishFocus();
        return;
    }

    [UIView animateWithDuration:complete ? 0.20 : 0.16
                          delay:0.0
                        options:UIViewAnimationOptionBeginFromCurrentState |
                                UIViewAnimationOptionCurveEaseOut
                     animations:^{
        current.transform = complete ? CGAffineTransformMakeTranslation(exitX, 0.0)
                                     : CGAffineTransformIdentity;
        target.transform = CGAffineTransformIdentity;
    } completion:^(BOOL finished) {
        (void)finished;
        finishFocus();
    }];
}

- (BOOL)performVerticalGestureIfNeededWithTranslation:(CGPoint)translation
                                              velocity:(CGPoint)velocity {
    BOOL translationVertical = std::fabs(translation.y) > std::fabs(translation.x) * kHorizontalDominance;
    BOOL velocityVertical = std::fabs(velocity.y) > std::fabs(velocity.x) * kHorizontalDominance;
    BOOL distanceReached = translationVertical && std::fabs(translation.y) >= kVerticalDistance;
    BOOL velocityReached = velocityVertical && std::fabs(velocity.y) >= kVerticalVelocity;
    if (self.verticalGestureHandler == nil || (!distanceReached && !velocityReached)) return NO;
    CGFloat directionValue = velocityReached ? velocity.y : translation.y;
    NSInteger direction = directionValue < 0.0 ? 1 : -1;
    [self finishInteractiveTransition:NO];
    self.verticalGestureHandler(direction);
    return YES;
}

- (BOOL)performHorizontalWorkspaceGestureIfNeededWithTranslation:(CGPoint)translation
                                                         velocity:(CGPoint)velocity {
    if (self.horizontalGestureHandler == nil) return NO;

    BOOL translationHorizontal =
        std::fabs(translation.x) > std::fabs(translation.y) * kHorizontalDominance;
    BOOL velocityHorizontal =
        std::fabs(velocity.x) > std::fabs(velocity.y) * kHorizontalDominance;
    CGFloat width = MAX(1.0, CGRectGetWidth(self.hostController.view.bounds));
    BOOL distanceReached = translationHorizontal &&
        std::fabs(translation.x) >= width * kCompletionDistanceFraction;
    BOOL velocityReached = velocityHorizontal &&
        std::fabs(velocity.x) >= kCompletionVelocity;
    if (!distanceReached && !velocityReached) return NO;

    CGFloat directionValue = velocityReached ? velocity.x : translation.x;
    NSInteger direction = directionValue < 0.0 ? 1 : -1;
    [self finishInteractiveTransition:NO];
    self.horizontalGestureHandler(direction);
    UISelectionFeedbackGenerator* feedback = [[UISelectionFeedbackGenerator alloc] init];
    [feedback selectionChanged];
    return YES;
}

#pragma mark - Gesture handling

- (void)handleFullscreenPan:(UIPanGestureRecognizer*)gesture {
    UIView* desktop = self.hostController.view;
    if (desktop == nil) return;

    switch (gesture.state) {
        case UIGestureRecognizerStateBegan:
            [self beginGesture];
            break;
        case UIGestureRecognizerStateChanged:
            // Workspace paging owns three-finger horizontal movement. Keep the
            // newer interactive fullscreen-app animation for the edge path.
            if (gesture == self.edgePanGesture || self.horizontalGestureHandler == nil) {
                [self updateInteractiveTransitionWithTranslation:[gesture translationInView:desktop]];
            }
            break;
        case UIGestureRecognizerStateEnded: {
            CGPoint translation = [gesture translationInView:desktop];
            CGPoint velocity = [gesture velocityInView:desktop];
            if (gesture == self.panGesture &&
                [self performVerticalGestureIfNeededWithTranslation:translation velocity:velocity]) {
                break;
            }
            if (gesture == self.panGesture &&
                [self performHorizontalWorkspaceGestureIfNeededWithTranslation:translation velocity:velocity]) {
                break;
            }

            BOOL translationHorizontal =
                std::fabs(translation.x) > std::fabs(translation.y) * kHorizontalDominance;
            BOOL velocityHorizontal =
                std::fabs(velocity.x) > std::fabs(velocity.y) * kHorizontalDominance;
            MosaicDesktopWindowView* current = self.currentWindow;
            if (current != nil && self.gestureWindows.count >= 2) {
                if (self.targetWindow == nil && (translationHorizontal || velocityHorizontal)) {
                    CGFloat directionValue = velocityHorizontal ? velocity.x : translation.x;
                    [self selectTargetForHorizontalTranslation:directionValue];
                }
                CGFloat width = MAX(1.0, CGRectGetWidth(current.bounds));
                BOOL distanceReached = translationHorizontal &&
                    std::fabs(translation.x) >= width * kCompletionDistanceFraction;
                BOOL velocityReached = velocityHorizontal &&
                    std::fabs(velocity.x) >= kCompletionVelocity;
                BOOL complete = self.targetWindow != nil && (distanceReached || velocityReached);
                [self finishInteractiveTransition:complete];
                break;
            }

            [self finishInteractiveTransition:NO];
            break;
        }
        case UIGestureRecognizerStateCancelled:
        case UIGestureRecognizerStateFailed:
            [self finishInteractiveTransition:NO];
            break;
        default:
            break;
    }
}

#pragma mark - UIGestureRecognizerDelegate

- (BOOL)gestureRecognizerShouldBegin:(UIGestureRecognizer*)gestureRecognizer {
    if (gestureRecognizer != self.panGesture && gestureRecognizer != self.edgePanGesture) {
        return YES;
    }
    if (UIAccessibilityIsVoiceOverRunning() || UIAccessibilityIsSwitchControlRunning()) return NO;

    NSUInteger fullscreenCount = [self fullscreenGuestWindows].count;
    if (gestureRecognizer == self.edgePanGesture) {
        if (fullscreenCount < 2 || [self topmostFullscreenGuestWindow] == nil) return NO;
        UIView* desktop = self.hostController.view;
        CGPoint location = [self.edgePanGesture locationInView:desktop];
        CGFloat width = CGRectGetWidth(desktop.bounds);
        CGFloat left = MAX(kEdgeActivationInset, desktop.safeAreaInsets.left);
        CGFloat right = MAX(kEdgeActivationInset, desktop.safeAreaInsets.right);
        return location.x <= left || location.x >= width - right;
    }

    CGPoint velocity = [self.panGesture velocityInView:self.hostController.view];
    CGFloat magnitude = std::hypot(velocity.x, velocity.y);
    if (magnitude <= 80.0) {
        // Begin early and direction-lock once the user's intent is measurable.
        // Workspace paging must remain available while the ordinary desktop is
        // active and therefore cannot depend on a visible fullscreen window.
        return self.verticalGestureHandler != nil ||
               self.horizontalGestureHandler != nil ||
               fullscreenCount >= 2;
    }

    BOOL horizontal = std::fabs(velocity.x) > std::fabs(velocity.y) * kHorizontalDominance;
    BOOL vertical = std::fabs(velocity.y) > std::fabs(velocity.x) * kHorizontalDominance;
    if (vertical) return self.verticalGestureHandler != nil;
    if (horizontal) {
        return self.horizontalGestureHandler != nil || fullscreenCount >= 2;
    }
    return NO;
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer*)gestureRecognizer
shouldRecognizeSimultaneouslyWithGestureRecognizer:(UIGestureRecognizer*)otherGestureRecognizer {
    (void)gestureRecognizer;
    (void)otherGestureRecognizer;
    return NO;
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer*)gestureRecognizer
shouldBeRequiredToFailByGestureRecognizer:(UIGestureRecognizer*)otherGestureRecognizer {
    // Dock screen-edge pans must wait: in fullscreen they would otherwise eat
    // the left/right swipe and only try to reveal a hidden Dock.
    return gestureRecognizer == self.edgePanGesture &&
           [otherGestureRecognizer isKindOfClass:UIScreenEdgePanGestureRecognizer.class];
}

@end

NS_ASSUME_NONNULL_END
