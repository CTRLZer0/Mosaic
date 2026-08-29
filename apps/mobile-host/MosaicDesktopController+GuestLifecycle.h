/*
 * Mosaic — desktop guest lifecycle helper.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: identity-checked removal of terminal guest presentation state.
 * Changelog:
 * - 2026-08-29: initial authoritative termination cleanup hook.
 */
#import "MosaicDesktopController.h"

NS_ASSUME_NONNULL_BEGIN

@class MosaicDesktopWindowView;
@class MosaicGuestConsoleController;

@interface MosaicDesktopController (GuestLifecycle)
- (void)mosaicRemoveTerminalGuestForEntryID:(NSString*)entryID
                                      window:(MosaicDesktopWindowView*)window
                                  controller:(MosaicGuestConsoleController*)controller;
@end

NS_ASSUME_NONNULL_END
