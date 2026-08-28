/*
 * Mosaic — remote input router.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicRemoteInputRouter.h"

#import "MosaicGuestConsoleController.h"

NS_ASSUME_NONNULL_BEGIN

NSNotificationName const MOSAICRemoteInputTargetDidChangeNotification =
    @"MOSAICRemoteInputTargetDidChangeNotification";

@implementation MosaicRemoteInputRouter {
    __weak MosaicGuestConsoleController* _activeGuestController;
}

+ (instancetype)sharedRouter {
    static MosaicRemoteInputRouter* router;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ router = [[self alloc] init]; });
    return router;
}

- (MosaicGuestConsoleController*)activeGuestController {
    return _activeGuestController;
}

- (void)setActiveGuestController:(MosaicGuestConsoleController*)activeGuestController {
    if (_activeGuestController == activeGuestController) return;
    _activeGuestController = activeGuestController;
    [NSNotificationCenter.defaultCenter
        postNotificationName:MOSAICRemoteInputTargetDidChangeNotification object:self];
}

- (BOOL)hasActiveGuest { return _activeGuestController != nil; }

- (void)sendPointerPhase:(NSString*)phase
          normalizedPoint:(CGPoint)normalizedPoint
                   buttons:(NSUInteger)buttons
                    button:(NSInteger)button {
    [_activeGuestController sendRemotePointerPhase:phase
                                   normalizedPoint:normalizedPoint
                                            buttons:buttons
                                             button:button];
}

- (void)sendScrollAtNormalizedPoint:(CGPoint)normalizedPoint
                             deltaX:(CGFloat)deltaX
                             deltaY:(CGFloat)deltaY {
    [_activeGuestController sendRemoteScrollAtNormalizedPoint:normalizedPoint
                                                       deltaX:deltaX
                                                       deltaY:deltaY];
}

- (void)sendKeyPhase:(NSString*)phase
             keyCode:(NSUInteger)keyCode
          characters:(NSString*)characters
           modifiers:(NSUInteger)modifiers
            isRepeat:(BOOL)isRepeat {
    [_activeGuestController sendRemoteKeyPhase:phase
                                       keyCode:keyCode
                                    characters:characters ?: @""
                                     modifiers:modifiers
                                      isRepeat:isRepeat];
}

@end

NS_ASSUME_NONNULL_END
