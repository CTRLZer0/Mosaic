/*
 * Mosaic — fullscreen presentation-page gesture coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: interactive three-finger paging between the current Desktop page and
 *         fullscreen guest pages, plus edge-driven fullscreen-app switching and
 *         vertical Mission Control/show-desktop routing. Presentation paging is
 *         deliberately independent from Mosaic Spaces/workspace navigation.
 * Changelog:
 * - 2026-09-01: restore Desktop <-> fullscreen page navigation without changing Spaces.
 * - 2026-08-31: recognize one-finger left/right edge swipes for direct fullscreen-app switching.
 * - 2026-08-31: remove horizontal desktop/Space routing.
 * - 2026-08-28: add vertical workspace gesture routing and accessibility conflict handling.
 * - 2026-08-28: initial interactive horizontal app switching gesture.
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
@property(nonatomic, assign) BOOL includesDesktopPage;
@property(nonatomic, assign) BOOL currentIsDesktop;
@property(nonatomic, assign) BOOL targetIsDesktop;
@property(nonatomic, assign) NSInteger targetStep;
@property(nonatomic, assign) BOOL targetPrepared;
@property(nonatomic, assign) BOOL targetOriginallyHidden;
@property(nonatomic, assign) CGFloat targetOriginalAlpha;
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

    // Keep the newer edge path as a direct app-to-app fast path. It does not
    // include the Desktop virtual page and therefore cannot change presentation
    // semantics of the restored three-finger gesture.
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

    // workspaceHidden means another Mosaic Space owns the window. Presentation
    // paging must never pull such a window into this desktop or rewrite its
    // spaceIdentifier. A page hidden only by this coordinator remains eligible.
    if (window.isWorkspaceHidden) return NO;
    if (!includeHidden && (window.hidden || window.alpha <= 0.01)) return NO;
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

- (void)beginGestureForRecognizer:(UIPanGestureRecognizer*)gesture {
    [self restoreTargetPresentation];
    self.gestureWindows = [self fullscreenGuestWindows];
    self.currentWindow = [self topmostFullscreenGuestWindow];
    self.includesDesktopPage = gesture == self.panGesture;
    self.currentIsDesktop = self.includesDesktopPage && self.currentWindow == nil;
    self.targetWindow = nil;
    self.targetIsDesktop = NO;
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
    target.alpha = self.targetOriginalAlpha;
    target.frame = self.targetOriginalFrame;
    self.targetPrepared = NO;
}

- (void)prepareTargetPresentation:(MosaicDesktopWindowView*)target {
    if (target == nil || target == self.currentWindow) return;
    if (self.targetPrepared && self.targetWindow == target) return;

    [self restoreTargetPresentation];
    self.targetOriginallyHidden = target.hidden;
    self.targetOriginalAlpha = target.alpha;
    self.targetOriginalFrame = target.frame;
    self.targetPrepared = YES;

    target.hidden = NO;
    target.alpha = 1.0;
    if (self.currentWindow != nil && !CGRectIsEmpty(self.currentWindow.frame)) {
        target.frame = self.currentWindow.frame;
    }
}

- (void)clearGestureState {
    self.gestureWindows = @[];
    self.currentWindow = nil;
    self.targetWindow = nil;
    self.includesDesktopPage = NO;
    self.currentIsDesktop = NO;
    self.targetIsDesktop = NO;
    self.targetStep = 0;
    self.targetPrepared = NO;
    self.targetOriginalAlpha = 1.0;
    self.targetOriginalFrame = CGRectZero;
}

- (NSUInteger)presentationPageCount {
    return self.gestureWindows.count + (self.includesDesktopPage ? 1u : 0u);
}

- (NSInteger)currentPresentationPageIndex {
    NSArray<MosaicDesktopWindowView*>* windows = self.gestureWindows;
    if (self.includesDesktopPage && self.currentIsDesktop) return 0;
    MosaicDesktopWindowView* current = self.currentWindow;
    if (current == nil) return NSNotFound;
    NSUInteger index = [windows indexOfObjectIdenticalTo:current];
    if (index == NSNotFound) return NSNotFound;
    return (NSInteger)index + (self.includesDesktopPage ? 1 : 0);
}

- (BOOL)hasTargetPresentationPage {
    return self.targetStep != 0 && (self.targetIsDesktop || self.targetWindow != nil);
}

- (void)selectTargetForHorizontalTranslation:(CGFloat)translationX {
    if (std::fabs(translationX) < kDirectionLockDistance) return;
    const NSInteger step = translationX < 0.0 ? 1 : -1;
    if (self.targetStep == step && [self hasTargetPresentationPage]) return;

    [self restoreTargetPresentation];
    self.targetWindow = nil;
    self.targetIsDesktop = NO;
    self.targetStep = 0;

    const NSUInteger pageCount = [self presentationPageCount];
    const NSInteger currentIndex = [self currentPresentationPageIndex];
    if (pageCount < 2 || currentIndex == NSNotFound) return;

    NSInteger targetIndex = (currentIndex + step) % (NSInteger)pageCount;
    if (targetIndex < 0) targetIndex += (NSInteger)pageCount;
    self.targetStep = step;

    if (self.includesDesktopPage && targetIndex == 0) {
        self.targetIsDesktop = YES;
        return;
    }

    const NSInteger windowIndex = targetIndex - (self.includesDesktopPage ? 1 : 0);
    if (windowIndex < 0 || windowIndex >= (NSInteger)self.gestureWindows.count) {
        self.targetStep = 0;
        return;
    }

    MosaicDesktopWindowView* target = self.gestureWindows[(NSUInteger)windowIndex];
    self.targetWindow = target;
    [self prepareTargetPresentation:target];

    MosaicDesktopWindowView* current = self.currentWindow;
    if (current != nil && current.superview == target.superview) {
        [current.superview insertSubview:target belowSubview:current];
    } else if (target.superview != nil) {
        // Desktop -> fullscreen: the incoming page must cover the ordinary
        // desktop while it slides in. No workspace mutation is involved.
        [target.superview bringSubviewToFront:target];
    }
}

- (void)updateInteractiveTransitionWithTranslation:(CGPoint)translation {
    if ([self presentationPageCount] < 2) return;
    if (std::fabs(translation.x) <= std::fabs(translation.y) * kHorizontalDominance) return;

    [self selectTargetForHorizontalTranslation:translation.x];
    if (![self hasTargetPresentationPage]) return;

    UIView* desktop = self.hostController.view;
    const CGFloat width = MAX(1.0, CGRectGetWidth(desktop.bounds));
    const CGFloat x = MIN(MAX(translation.x, -width), width);
    const CGFloat incomingOffset = self.targetStep > 0 ? width : -width;

    if (self.currentWindow != nil) {
        self.currentWindow.transform = CGAffineTransformMakeTranslation(x, 0.0);
    }
    if (self.targetWindow != nil) {
        self.targetWindow.transform = CGAffineTransformMakeTranslation(x + incomingOffset, 0.0);
    }
    // targetIsDesktop needs no synthetic view: translating the current
    // fullscreen window naturally reveals the real, still-live Desktop below.
}

- (void)finishInteractiveTransition:(BOOL)complete {
    MosaicDesktopWindowView* current = self.currentWindow;
    MosaicDesktopWindowView* target = self.targetWindow;
    const BOOL hasTarget = [self hasTargetPresentationPage];

    if (!complete || !hasTarget) {
        current.transform = CGAffineTransformIdentity;
        [self restoreTargetPresentation];
        [self clearGestureState];
        return;
    }

    UIView* desktop = self.hostController.view;
    const CGFloat width = MAX(1.0, CGRectGetWidth(desktop.bounds));
    const CGFloat exitX = self.targetStep > 0 ? -width : width;
    const BOOL reduceMotion = [NSUserDefaults.standardUserDefaults boolForKey:kMosaicReduceMotionKey];

    void (^commitPage)(void) = ^{
        if (current != nil) {
            current.transform = CGAffineTransformIdentity;
            // Hiding is presentation state only. Keep isZoomed, minimized,
            // workspaceHidden and spaceIdentifier untouched so the page can be
            // restored without changing desktop/workspace ownership.
            current.hidden = YES;
        }

        if (target != nil) {
            target.transform = CGAffineTransformIdentity;
            target.hidden = NO;
            target.alpha = 1.0;
            self.targetPrepared = NO;
            id<MosaicDesktopWindowViewDelegate> delegate = target.delegate;
            [delegate desktopWindowDidRequestFocus:target];
        }

        UISelectionFeedbackGenerator* feedback = [[UISelectionFeedbackGenerator alloc] init];
        [feedback selectionChanged];
        [self clearGestureState];
    };

    if (reduceMotion) {
        commitPage();
        return;
    }

    [UIView animateWithDuration:0.20
                          delay:0.0
                        options:UIViewAnimationOptionBeginFromCurrentState |
                                UIViewAnimationOptionCurveEaseOut
                     animations:^{
        if (current != nil) {
            current.transform = CGAffineTransformMakeTranslation(exitX, 0.0);
        }
        if (target != nil) target.transform = CGAffineTransformIdentity;
    } completion:^(BOOL finished) {
        (void)finished;
        commitPage();
    }];
}

- (BOOL)performVerticalGestureIfNeededWithTranslation:(CGPoint)translation
                                              velocity:(CGPoint)velocity {
    const BOOL translationVertical =
        std::fabs(translation.y) > std::fabs(translation.x) * kHorizontalDominance;
    const BOOL velocityVertical =
        std::fabs(velocity.y) > std::fabs(velocity.x) * kHorizontalDominance;
    const BOOL distanceReached = translationVertical && std::fabs(translation.y) >= kVerticalDistance;
    const BOOL velocityReached = velocityVertical && std::fabs(velocity.y) >= kVerticalVelocity;
    if (self.verticalGestureHandler == nil || (!distanceReached && !velocityReached)) return NO;

    const CGFloat directionValue = velocityReached ? velocity.y : translation.y;
    const NSInteger direction = directionValue < 0.0 ? 1 : -1;
    [self finishInteractiveTransition:NO];
    self.verticalGestureHandler(direction);
    return YES;
}

#pragma mark - Gesture handling

- (void)handleFullscreenPan:(UIPanGestureRecognizer*)gesture {
    UIView* desktop = self.hostController.view;
    if (desktop == nil) return;

    switch (gesture.state) {
        case UIGestureRecognizerStateBegan:
            [self beginGestureForRecognizer:gesture];
            break;
        case UIGestureRecognizerStateChanged:
            [self updateInteractiveTransitionWithTranslation:[gesture translationInView:desktop]];
            break;
        case UIGestureRecognizerStateEnded: {
            const CGPoint translation = [gesture translationInView:desktop];
            const CGPoint velocity = [gesture velocityInView:desktop];
            if (gesture == self.panGesture &&
                [self performVerticalGestureIfNeededWithTranslation:translation velocity:velocity]) {
                break;
            }

            const BOOL translationHorizontal =
                std::fabs(translation.x) > std::fabs(translation.y) * kHorizontalDominance;
            const BOOL velocityHorizontal =
                std::fabs(velocity.x) > std::fabs(velocity.y) * kHorizontalDominance;
            if ((translationHorizontal || velocityHorizontal) && ![self hasTargetPresentationPage]) {
                const CGFloat directionValue = velocityHorizontal ? velocity.x : translation.x;
                [self selectTargetForHorizontalTranslation:directionValue];
            }

            const CGFloat width = MAX(1.0, CGRectGetWidth(desktop.bounds));
            const BOOL distanceReached = translationHorizontal &&
                std::fabs(translation.x) >= width * kCompletionDistanceFraction;
            const BOOL velocityReached = velocityHorizontal &&
                std::fabs(velocity.x) >= kCompletionVelocity;
            const BOOL complete = [self hasTargetPresentationPage] &&
                (distanceReached || velocityReached);
            [self finishInteractiveTransition:complete];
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

    const NSUInteger fullscreenCount = [self fullscreenGuestWindows].count;
    if (gestureRecognizer == self.edgePanGesture) {
        // Edge switching remains app-only and therefore needs two app pages and
        // a visible current fullscreen page.
        if (fullscreenCount < 2 || [self topmostFullscreenGuestWindow] == nil) return NO;
        UIView* desktop = self.hostController.view;
        const CGPoint location = [self.edgePanGesture locationInView:desktop];
        const CGFloat width = CGRectGetWidth(desktop.bounds);
        const CGFloat left = MAX(kEdgeActivationInset, desktop.safeAreaInsets.left);
        const CGFloat right = MAX(kEdgeActivationInset, desktop.safeAreaInsets.right);
        return location.x <= left || location.x >= width - right;
    }

    const CGPoint velocity = [self.panGesture velocityInView:self.hostController.view];
    const CGFloat magnitude = std::hypot(velocity.x, velocity.y);
    if (magnitude <= 80.0) {
        // One fullscreen app already forms two pages with the virtual Desktop.
        return self.verticalGestureHandler != nil || fullscreenCount >= 1;
    }

    const BOOL horizontal = std::fabs(velocity.x) > std::fabs(velocity.y) * kHorizontalDominance;
    const BOOL vertical = std::fabs(velocity.y) > std::fabs(velocity.x) * kHorizontalDominance;
    if (vertical) return self.verticalGestureHandler != nil;
    if (horizontal) return fullscreenCount >= 1;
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
    // the direct left/right app-switch gesture.
    return gestureRecognizer == self.edgePanGesture &&
           [otherGestureRecognizer isKindOfClass:UIScreenEdgePanGestureRecognizer.class];
}

@end

NS_ASSUME_NONNULL_END
