/*
 * Mosaic — desktop guest lifecycle coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: identity-checked teardown entry point shared by launch completion and
 *         authoritative runner termination paths.
 * Changelog:
 * - 2026-08-29: centralize terminal guest destruction behind one identity-safe hook.
 * - 2026-08-29: initial authoritative termination cleanup hook.
 */
#import "MosaicDesktopController.h"

NS_ASSUME_NONNULL_BEGIN

@class MosaicDesktopWindowView;
@class MosaicGuestConsoleController;

@interface MosaicDesktopController (GuestLifecycle)
/// Removes one exact guest presentation only when both the registered window
/// and controller still match the terminating generation. The implementation
/// clears registries before UIKit teardown and performs deterministic focus
/// handoff when the destroyed window was active.
- (void)mosaicRemoveTerminalGuestForEntryID:(NSString*)entryID
                                      window:(MosaicDesktopWindowView*)window
                                  controller:(MosaicGuestConsoleController*)controller;
@end

NS_ASSUME_NONNULL_END
