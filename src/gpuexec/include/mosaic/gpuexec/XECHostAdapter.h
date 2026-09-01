/*
 * Mosaic — MosaicXEC host adapter
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: binds externally owned Mosaic process resources into the standalone
 * MosaicXEC host-services boundary while keeping MosaicXEC independent from
 * Mosaic loader/graphics/runtime types.
 */
#pragma once

namespace mosaic::gpuexec {

/// Installs Mosaic-owned process services into external MosaicXEC. In local
/// backend mode this is a no-op, allowing existing call sites to remain stable
/// during the incremental extraction.
void installMosaicXECHostServices() noexcept;

/// Returns the process-wide Metal device XEC must use. During extraction this
/// gives local and external tiers one identity-preserving access point: local
/// mode forwards directly to GraphicsBridge, while external mode resolves the
/// same device through MosaicXEC host services.
[[nodiscard]] void* mosaicXECMetalDevice() noexcept;

}  // namespace mosaic::gpuexec
