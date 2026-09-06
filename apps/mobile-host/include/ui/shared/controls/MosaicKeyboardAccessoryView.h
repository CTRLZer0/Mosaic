/*
 * Mosaic — native-looking extended keyboard accessory.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

typedef void (^MOSAICKeyboardAccessoryKeyHandler)(NSString* identifier,
                                                   NSUInteger keyCode,
                                                   NSString* characters,
                                                   NSUInteger modifiers);

@interface MosaicKeyboardAccessoryView : UIInputView
- (instancetype)initWithKeyHandler:(MOSAICKeyboardAccessoryKeyHandler)handler;
- (void)reloadFromPreferences;
@end

NS_ASSUME_NONNULL_END
