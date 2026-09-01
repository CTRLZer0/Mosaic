/*
 * Mosaic — concurrent iPhone experience.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: multi-guest registry and lifecycle-safe phone app switching.
 * Changelog:
 * - 2026-08-29: initial concurrent guest experience above snapshot-backed phone UI.
 */
#pragma once

#import "MosaicPhoneExperienceController.h"

NS_ASSUME_NONNULL_BEGIN

/// Keeps the existing phone visual language while replacing the legacy single
/// active-guest pointer with a per-entry registry. Runner admission remains
/// centralized in MosaicRunnerResourceManager/isolated runner slots.
@interface MosaicPhoneConcurrentExperienceController : MosaicPhoneExperienceController
@end

NS_ASSUME_NONNULL_END
