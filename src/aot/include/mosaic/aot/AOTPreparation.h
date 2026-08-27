/*
 * Mosaic — automatic AOT preparation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validates, creates and atomically refreshes bundle-local AOT images.
 * Changelog:
 * - 2026-08-27: initial automatic preparation service.
 */
#pragma once

#include <string>

#include <mosaic/core/Status.h>

namespace mosaic::aot {

struct AOTPreparationResult {
    std::string imagePath;
    bool generated = false;
};

/// Ensures that a valid AOT artifact exists for an ARM64 application bundle.
/// Cache validation includes the source executable stamp and AOT format version.
class AOTPreparationService {
public:
    core::Status ensureForBundle(const std::string& bundlePath,
                                 AOTPreparationResult& result) const;
};

}  // namespace mosaic::aot
