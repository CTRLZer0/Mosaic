/*
 * Mosaic — external MosaicXEC host integration contract.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: binds Mosaic-owned process resources to the standalone MosaicXEC
 * backend without duplicating execution or Metal implementation code locally.
 */
#pragma once

namespace mosaic::xec {

/// Installs Mosaic's current host-resource providers into MosaicXEC.
void installMosaicXECHostServices() noexcept;

/// Returns the Metal device exposed to MosaicXEC after installing the Mosaic
/// provider. The returned object remains owned by Mosaic's graphics runtime.
[[nodiscard]] void* mosaicXECMetalDevice() noexcept;

}  // namespace mosaic::xec
