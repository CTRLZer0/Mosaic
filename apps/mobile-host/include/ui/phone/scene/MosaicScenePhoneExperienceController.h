/*
 * Mosaic — scene-owned iPhone experience.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: phone-local guest admission and runner focus policy.
 * Changelog:
 * - 2026-08-29: initial resource-aware iPhone scene layer.
 */
#pragma once

#import "MosaicPhoneExperienceController.h"

NS_ASSUME_NONNULL_BEGIN

/// Keeps the current phone shell intentionally single-guest while the global
/// four-slot pool remains available to independent desktop/external scenes.
/// It also makes phone surface focus authoritative for LRU policy.
@interface MosaicScenePhoneExperienceController : MosaicPhoneExperienceController
@end

NS_ASSUME_NONNULL_END
