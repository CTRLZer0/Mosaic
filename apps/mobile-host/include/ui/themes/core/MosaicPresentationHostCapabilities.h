/*
 * Mosaic — optional capabilities exposed by presentation hosts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@class MosaicGuestConsoleController;

typedef void (^MosaicPresentationFocusedGuestHandler)(
    MosaicGuestConsoleController* _Nullable controller,
    NSString* _Nullable entryID);

@protocol MosaicFocusedGuestPresentationHost <NSObject>
@property(nonatomic, copy, nullable) MosaicPresentationFocusedGuestHandler focusedGuestDidChangeHandler;
@end

@protocol MosaicGuestTerminationPresentationHost <NSObject>
- (void)mosaicHandleTerminalGuestController:(MosaicGuestConsoleController*)controller;
@end
@protocol MosaicExternalDisplayControlPresentationHost <NSObject>
/// Lets each presentation theme own the placement and interaction used to open
/// the external-display control surface. The coordinator only supplies state
/// and a presentation-neutral action.
- (void)mosaicSetExternalDisplayControlAvailable:(BOOL)available
                                      activation:(dispatch_block_t)activation;
@end

NS_ASSUME_NONNULL_END
