/*
 * Mosaic — 32-bit Mach-O inspection.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounds-checked inspection of legacy little-endian ARM Mach-O images.
 *
 * ABI behavior and ARMv7 FAT-selection semantics were cross-checked against
 * unidbg's iOS Mach-O loader (Apache-2.0). This implementation is adapted to
 * Mosaic's native C++ loader model and does not embed unidbg's Java runtime.
 */
#pragma once

#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::loader {

class MachO32Inspector {
public:
    core::Status inspectImage(const std::string& path, ImageInfo& out) const;
};

}  // namespace mosaic::loader
