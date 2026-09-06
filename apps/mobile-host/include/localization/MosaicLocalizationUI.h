/*
 * Mosaic — live UIKit relocalization support.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Installs one process-wide observer that updates already-instantiated UIKit
/// surfaces when MOSAICSetLanguageCode() changes the active catalog.
FOUNDATION_EXPORT void MOSAICInstallLiveLocalizationRefresh(void);

NS_ASSUME_NONNULL_END
