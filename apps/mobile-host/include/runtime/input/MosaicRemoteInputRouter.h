/*
 * Mosaic — remote input router.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: weak routing of phone-controller input to the current guest target.
 * Changelog:
 * - 2026-08-29: add conditional target clearing for concurrent scene-safe focus changes.
 */
#import <UIKit/UIKit.h>

@class MosaicGuestConsoleController;

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MOSAICRemoteInputTargetDidChangeNotification;

@interface MosaicRemoteInputRouter : NSObject
+ (instancetype)sharedRouter;

/// The guest that currently owns remote phone/controller input. This is a
/// presentation/focus target, not a registry of all live guest processes.
@property(nonatomic, weak, nullable) MosaicGuestConsoleController* activeGuestController;
@property(nonatomic, readonly) BOOL hasActiveGuest;

/// Clears the target only when it still matches `controller`. This prevents a
/// late minimize/termination from App A from erasing a newer focus on App B.
- (void)clearActiveGuestControllerIfMatches:(MosaicGuestConsoleController*)controller;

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