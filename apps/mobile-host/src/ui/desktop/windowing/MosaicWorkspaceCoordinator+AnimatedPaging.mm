/*
 * Mosaic — animated workspace paging.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: macOS-like horizontal Space transitions while preserving the existing
 *         workspace visibility and persistence model.
 * Changelog:
 * - 2026-08-29: animate three-finger Space paging and publish Space changes.
 */
#import "MosaicWorkspaceCoordinator.h"

#import <objc/runtime.h>

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMosaicWorkspaceDidChangeSpaceNotification =
    @"dev.mosaic.workspace.did-change-space";
static NSString* const kMosaicReduceMotionKey = @"MOSAICReduceMotion";

static UIViewController* _Nullable MOSAICWorkspaceHost(MosaicWorkspaceCoordinator* coordinator) {
    @try {
        id host = [coordinator valueForKey:@"hostController"];
        return [host isKindOfClass:UIViewController.class] ? host : nil;
    } @catch (__unused NSException* exception) {
        return nil;
    }
}

@interface MosaicWorkspaceCoordinator (AnimatedPagingPrivate)
- (void)mosaic_animatedCycleSpaceByOffset:(NSInteger)offset;
@end

@implementation MosaicWorkspaceCoordinator (AnimatedPaging)

+ (void)load {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        Method original = class_getInstanceMethod(self, @selector(cycleSpaceByOffset:));
        Method replacement = class_getInstanceMethod(self, @selector(mosaic_animatedCycleSpaceByOffset:));
        if (original != NULL && replacement != NULL) {
            method_exchangeImplementations(original, replacement);
        }
    });
}

- (void)mosaic_animatedCycleSpaceByOffset:(NSInteger)offset {
    NSInteger before = self.currentSpaceIndex;
    UIViewController* host = MOSAICWorkspaceHost(self);
    UIView* hostView = host.view;
    BOOL reduceMotion = [NSUserDefaults.standardUserDefaults boolForKey:kMosaicReduceMotionKey];

    UIView* fromSnapshot = nil;
    if (!reduceMotion && hostView != nil && !CGRectIsEmpty(hostView.bounds)) {
        fromSnapshot = [hostView snapshotViewAfterScreenUpdates:NO];
        fromSnapshot.frame = hostView.bounds;
    }

    // Swizzled selector invokes the coordinator's original state transition.
    [self mosaic_animatedCycleSpaceByOffset:offset];
    NSInteger after = self.currentSpaceIndex;
    if (before == after) return;

    [NSNotificationCenter.defaultCenter
        postNotificationName:kMosaicWorkspaceDidChangeSpaceNotification object:self];

    if (reduceMotion || hostView == nil || fromSnapshot == nil || CGRectIsEmpty(hostView.bounds)) {
        return;
    }

    [hostView layoutIfNeeded];
    UIView* toSnapshot = [hostView snapshotViewAfterScreenUpdates:YES];
    if (toSnapshot == nil) return;

    CGRect bounds = hostView.bounds;
    CGFloat width = MAX(CGRectGetWidth(bounds), 1.0);
    CGFloat direction = offset >= 0 ? 1.0 : -1.0;

    UIView* overlay = [[UIView alloc] initWithFrame:bounds];
    overlay.userInteractionEnabled = NO;
    overlay.clipsToBounds = YES;
    overlay.backgroundColor = UIColor.clearColor;
    fromSnapshot.frame = bounds;
    toSnapshot.frame = CGRectOffset(bounds, direction * width, 0.0);
    [overlay addSubview:fromSnapshot];
    [overlay addSubview:toSnapshot];
    [hostView addSubview:overlay];

    [UIView animateWithDuration:0.30
                          delay:0.0
                        options:UIViewAnimationOptionBeginFromCurrentState |
                                UIViewAnimationOptionCurveEaseInOut
                     animations:^{
        fromSnapshot.frame = CGRectOffset(bounds, -direction * width, 0.0);
        toSnapshot.frame = bounds;
    } completion:^(BOOL finished) {
        (void)finished;
        [overlay removeFromSuperview];
    }];
}

@end

NS_ASSUME_NONNULL_END
