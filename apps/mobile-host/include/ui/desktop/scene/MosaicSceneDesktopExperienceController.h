/*
 * Mosaic — scene-owned desktop experience.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: scene-local guest focus and terminal presentation cleanup layered on
 *         top of MosaicDesktopExperienceController.
 * Changelog:
 * - 2026-08-29: initial scene ownership layer for concurrent guest desktops.
 */
#pragma once

#import "MosaicDesktopExperienceController.h"

NS_ASSUME_NONNULL_BEGIN

/// Adds no new visual surface. It makes the existing desktop experience safe
/// for concurrent scenes by binding guest focus and terminal cleanup to this
/// exact controller instance instead of process-global state.
@interface MosaicSceneDesktopExperienceController : MosaicDesktopExperienceController
@end

NS_ASSUME_NONNULL_END
