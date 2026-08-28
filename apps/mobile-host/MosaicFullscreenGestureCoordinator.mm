/*
 * Mosaic — fullscreen gesture coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: interactive three-finger paging across fullscreen guest applications.
 * Changelog:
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

@interface MosaicFullscreenGestureCoordinator () <UIGestureRecognizerDelegate>
@property(nonatomic, weak) UIViewController* hostController;
@property(nonatomic, strong) UIPanGestureRecognizer* panGesture;
@property(nonatomic, strong) NSArray<MosaicDesktopWindowView*>* gestureWindows;
@property(nonatomic, weak, nullable) MosaicDesktopWindowView* currentWindow;
@property(nonatomic, weak, nullable) MosaicDesktopWindowView* targetWindow;
@property(nonatomic, assign) NSInteger targetStep;
@end

@implementation MosaicFullscreenGestureCoordinator

- (instancetype)initWithHostController:(UIViewController*)hostController {
    self = [super init];
    if (!self) return nil;

    _hostController = hostController;
    [hostController loadViewIfNeeded];

    // Apple reserves three-finger gestures for Accessibility Zoom when that
    // feature is enabled. Register the conflict once so iOS can present the
    // user's choice rather than silently stealing either Mosaic or Zoom.
    static dispatch_once_t zoomConflictToken;
    dispatch_once(&zoomConflictToken, ^{
        UIAccessibilityRegisterGestureConflictWithZoom();
    });

    _panGesture = [[UIPanGestureRecognizer alloc] initWithTarget:self
                                                         action:@selector(handleThreeFingerPan:)];
    _panGesture.minimumNumberOfTouches = 3;
    _panGesture.maximumNumberOfTouches = 3;
    // Once the desktop gesture is recognized, cancel any provisional guest
    // touch sequence. MosaicGuestInputView converts cancellation into mouse-up,
    // so an app cannot be left with a synthetic button held while switching.
    _panGesture.cancelsTouchesInView = YES;
    _panGesture.delaysTouchesBegan = NO;
    _panGesture.delaysTouchesEnded = NO;
    _panGesture.delegate = self;
    [hostController.view addGestureRecognizer:_panGesture];
    return self;
}

#pragma mark - Window discovery

- (BOOL)isEligibleFullscreenGuestWindow:(UIView*)view {
    if (![view isKindOfClass:MosaicDesktopWindowView.class]) return NO;
    MosaicDesktopWindowView* window = (MosaicDesktopWindowView*)view;
    return window.representedEntryID.length > 0 &&
           window.isZoomed && !window.isMinimized && !window.hidden &&
           window.alpha > 0.01;
}

- (NSArray<MosaicDesktopWindowView*>*)fullscreenGuestWindows {
    UIView* desktop = self.hostController.view;
    if (desktop == nil) return @[];

    // If an application eventually owns multiple fullscreen windows, keep only
    // its topmost one for this app-level gesture. Window-to-window navigation
    // remains a separate concern from application switching.
    NSMutableDictionary<NSString*, MosaicDesktopWindowView*>* topWindowByEntry =
        [NSMutableDictionary dictionary];
    for (UIView* view in [desktop.subviews reverseObjectEnumerator]) {
        if (![self isEligibleFullscreenGuestWindow:view]) continue;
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
        if ([self isEligibleFullscreenGuestWindow:view]) {
            return (MosaicDesktopWindowView*)view;
        }
    }
    return nil;
}

#pragma mark - Gesture state

- (void)beginGesture {
    self.gestureWindows = [self fullscreenGuestWindows];
    self.currentWindow = [self topmostFullscreenGuestWindow];
    self.targetWindow = nil;
    self.targetStep = 0;
    for (MosaicDesktopWindowView* window in self.gestureWindows) {
        window.transform = CGAffineTransformIdentity;
    }
}

- (void)clearGestureState {
    self.gestureWindows = @[];
    self.currentWindow = nil;
    self.targetWindow = nil;
    self.targetStep = 0;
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

    self.targetWindow.transform = CGAffineTransformIdentity;
    self.targetStep = step;
    self.targetWindow = [self targetWindowForStep:step];
    MosaicDesktopWindowView* current = self.currentWindow;
    MosaicDesktopWindowView* target = self.targetWindow;
    if (current != nil && target != nil && current.superview == target.superview) {
        [current.superview insertSubview:target belowSubview:current];
    }
}

- (void)updateInteractiveTransitionWithTranslation:(CGPoint)translation {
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
        [self clearGestureState];
        return;
    }
    if (target == nil) {
        current.transform = CGAffineTransformIdentity;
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
            id<MosaicDesktopWindowViewDelegate> delegate = target.delegate;
            [delegate desktopWindowDidRequestFocus:target];
            UISelectionFeedbackGenerator* feedback = [[UISelectionFeedbackGenerator alloc] init];
            [feedback selectionChanged];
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

#pragma mark - Gesture handling

- (void)handleThreeFingerPan:(UIPanGestureRecognizer*)gesture {
    UIView* desktop = self.hostController.view;
    if (desktop == nil) return;

    switch (gesture.state) {
        case UIGestureRecognizerStateBegan:
            [self beginGesture];
            break;
        case UIGestureRecognizerStateChanged:
            [self updateInteractiveTransitionWithTranslation:[gesture translationInView:desktop]];
            break;
        case UIGestureRecognizerStateEnded: {
            CGPoint translation = [gesture translationInView:desktop];
            CGPoint velocity = [gesture velocityInView:desktop];
            BOOL translationHorizontal =
                std::fabs(translation.x) > std::fabs(translation.y) * kHorizontalDominance;
            BOOL velocityHorizontal =
                std::fabs(velocity.x) > std::fabs(velocity.y) * kHorizontalDominance;

            if (self.targetWindow == nil && velocityHorizontal) {
                [self selectTargetForHorizontalTranslation:velocity.x];
            }

            MosaicDesktopWindowView* current = self.currentWindow;
            CGFloat width = current != nil ? MAX(1.0, CGRectGetWidth(current.bounds)) : 1.0;
            BOOL distanceReached = translationHorizontal &&
                std::fabs(translation.x) >= width * kCompletionDistanceFraction;
            BOOL velocityReached = velocityHorizontal &&
                std::fabs(velocity.x) >= kCompletionVelocity;
            BOOL complete = self.targetWindow != nil && (distanceReached || velocityReached);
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
    if (gestureRecognizer != self.panGesture) return YES;

    // Three-finger swipes are meaningful accessibility gestures under
    // VoiceOver/Switch Control. Mosaic must not compete with those modes.
    if (UIAccessibilityIsVoiceOverRunning() || UIAccessibilityIsSwitchControlRunning()) return NO;

    NSArray<MosaicDesktopWindowView*>* windows = [self fullscreenGuestWindows];
    if (windows.count < 2 || [self topmostFullscreenGuestWindow] == nil) return NO;

    CGPoint velocity = [self.panGesture velocityInView:self.hostController.view];
    CGFloat magnitude = std::hypot(velocity.x, velocity.y);
    if (magnitude > 80.0 &&
        std::fabs(velocity.x) <= std::fabs(velocity.y) * kHorizontalDominance) {
        return NO;
    }
    return YES;
}

@end

NS_ASSUME_NONNULL_END
