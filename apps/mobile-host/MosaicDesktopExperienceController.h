/*
 * Mosaic — desktop experience controller.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: premium desktop UX orchestration above runtime/lifecycle ownership.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#import "MosaicDesktopController.h"

NS_ASSUME_NONNULL_BEGIN

/// Adds workspace-oriented UX (Mission Control, Spaces, snapping, command
/// palette, guest menus and presentation restore) without moving guest
/// lifecycle/runtime responsibilities out of MosaicDesktopController.
@interface MosaicDesktopExperienceController : MosaicDesktopController
@end

NS_ASSUME_NONNULL_END
