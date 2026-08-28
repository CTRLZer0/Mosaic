/*
 * Mosaic — guest remote input bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: normalized external-controller input routed through the existing
 * guest input transport without synthesizing UIKit events.
 * Changelog:
 * - 2026-08-29: initial external-display remote input bridge.
 */
#import "MosaicGuestConsoleController.h"

NS_ASSUME_NONNULL_BEGIN

/// These selectors are private implementation details of the main guest
/// controller. Keeping the adapter in a category lets the normal touch/keyboard
/// path remain unchanged while reusing exactly the same serialized transport.
@interface MosaicGuestConsoleController (MosaicRemoteInputPrivate)
- (UIView*)guestImageView;
- (void)sendGuestMouseEvent:(NSString*)kind point:(CGPoint)point
                    buttons:(NSUInteger)buttons button:(NSInteger)button;
- (void)sendGuestKeyEvent:(NSString*)kind keyCode:(NSUInteger)keyCode
               characters:(NSString*)characters modifiers:(NSUInteger)modifiers
                 isRepeat:(BOOL)isRepeat;
- (void)sendGuestScrollEventAtPoint:(CGPoint)point deltaX:(CGFloat)deltaX
                             deltaY:(CGFloat)deltaY;
@end

@implementation MosaicGuestConsoleController (RemoteInput)

static CGPoint MOSAICPointForNormalizedGuestInput(UIView* inputView, CGPoint normalizedPoint) {
    CGFloat x = MIN(1.0, MAX(0.0, normalizedPoint.x));
    CGFloat y = MIN(1.0, MAX(0.0, normalizedPoint.y));
    CGRect bounds = inputView.bounds;
    return CGPointMake(CGRectGetMinX(bounds) + CGRectGetWidth(bounds) * x,
                       CGRectGetMinY(bounds) + CGRectGetHeight(bounds) * y);
}

- (void)sendRemotePointerPhase:(NSString*)phase
                normalizedPoint:(CGPoint)normalizedPoint
                         buttons:(NSUInteger)buttons
                          button:(NSInteger)button {
    if (phase.length == 0) return;
    UIView* inputView = [self guestImageView];
    if (inputView == nil || CGRectIsEmpty(inputView.bounds)) return;
    CGPoint point = MOSAICPointForNormalizedGuestInput(inputView, normalizedPoint);
    [self sendGuestMouseEvent:phase point:point buttons:buttons button:button];
}

- (void)sendRemoteScrollAtNormalizedPoint:(CGPoint)normalizedPoint
                                   deltaX:(CGFloat)deltaX
                                   deltaY:(CGFloat)deltaY {
    UIView* inputView = [self guestImageView];
    if (inputView == nil || CGRectIsEmpty(inputView.bounds)) return;
    CGPoint point = MOSAICPointForNormalizedGuestInput(inputView, normalizedPoint);
    [self sendGuestScrollEventAtPoint:point deltaX:deltaX deltaY:deltaY];
}

- (void)sendRemoteKeyPhase:(NSString*)phase
                   keyCode:(NSUInteger)keyCode
                characters:(NSString*)characters
                 modifiers:(NSUInteger)modifiers
                  isRepeat:(BOOL)isRepeat {
    if (phase.length == 0) return;
    [self sendGuestKeyEvent:phase
                    keyCode:keyCode
                 characters:characters ?: @""
                  modifiers:modifiers
                   isRepeat:isRepeat];
}

@end

NS_ASSUME_NONNULL_END
