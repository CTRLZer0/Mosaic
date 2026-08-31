/*
 * Mosaic — iPhone guest lifecycle helper.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: identity-checked cleanup after an authoritative runner termination.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#import "MosaicPhoneController.h"

NS_ASSUME_NONNULL_BEGIN

@class MosaicGuestConsoleController;

@interface MosaicPhoneController (GuestLifecycle)
- (void)mosaicHandleTerminalGuestController:(MosaicGuestConsoleController*)controller;
@end

NS_ASSUME_NONNULL_END
