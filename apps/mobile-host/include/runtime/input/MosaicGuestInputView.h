/*
 * Mosaic — guest UIKit input adapter.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: UIKit contact/keyboard source adapter for backend-neutral guest input.
 * Changelog:
 * - 2026-08-31: extract guest input view from presentation controller.
 */
#pragma once

#import <UIKit/UIKit.h>

#import "MosaicInputTransport.h"

NS_ASSUME_NONNULL_BEGIN

typedef void (^MosaicGuestMouseHandler)(MOSAICGuestInputKind kind,
                                         CGPoint point,
                                         NSUInteger buttons,
                                         NSInteger button);
typedef void (^MosaicGuestKeyHandler)(MOSAICGuestInputKind kind,
                                       NSUInteger keyCode,
                                       NSString* characters,
                                       NSUInteger modifiers,
                                       BOOL isRepeat);
typedef void (^MosaicGuestScrollHandler)(CGPoint point,
                                          CGFloat deltaX,
                                          CGFloat deltaY);

/// Thin UIKit source/scheduler adapter. Touch intent, gesture arbitration and
/// pointer lifecycle live in the platform-neutral TouchInputEngine; this view
/// only converts UIKit samples and forwards the resulting normalized actions.
@interface MosaicGuestInputView : UIImageView <UIKeyInput>
@property(nonatomic, copy, nullable) MosaicGuestMouseHandler mouseHandler;
@property(nonatomic, copy, nullable) MosaicGuestKeyHandler keyHandler;
@property(nonatomic, copy, nullable) MosaicGuestScrollHandler scrollHandler;
@end

NS_ASSUME_NONNULL_END
