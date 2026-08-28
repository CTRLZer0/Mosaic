/*
 * Mosaic — remote input router.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: weak routing of phone-controller input to the current guest target.
 */
#import <UIKit/UIKit.h>

@class MosaicGuestConsoleController;

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MOSAICRemoteInputTargetDidChangeNotification;

@interface MosaicRemoteInputRouter : NSObject
+ (instancetype)sharedRouter;

@property(nonatomic, weak, nullable) MosaicGuestConsoleController* activeGuestController;
@property(nonatomic, readonly) BOOL hasActiveGuest;

- (void)sendPointerPhase:(NSString*)phase
          normalizedPoint:(CGPoint)normalizedPoint
                   buttons:(NSUInteger)buttons
                    button:(NSInteger)button;
- (void)sendScrollAtNormalizedPoint:(CGPoint)normalizedPoint
                             deltaX:(CGFloat)deltaX
                             deltaY:(CGFloat)deltaY;
- (void)sendKeyPhase:(NSString*)phase
             keyCode:(NSUInteger)keyCode
          characters:(NSString*)characters
           modifiers:(NSUInteger)modifiers
            isRepeat:(BOOL)isRepeat;
@end

NS_ASSUME_NONNULL_END
