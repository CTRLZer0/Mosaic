/*
 * Mosaic — architecture-aware Mach-O image inspection.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <cstdint>
#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::loader {

// Selects the appropriate bounded parser for a Mach-O image without changing
// MachOLoader's 64-bit materialization contract. Modern slices are preferred
// by default in universal binaries; callers that already inspect a Legacy32
// closure may request ARMv7/ARMv7s-first inspection explicitly.
enum class MachOImageInspectionPreference : uint8_t {
    ModernFirst,
    Legacy32First,
};

class MachOImageInspector {
  public:
    core::Status inspectImage(const std::string& path, ImageInfo& out,
                              MachOImageInspectionPreference preference =
                                  MachOImageInspectionPreference::ModernFirst) const;
};

} // namespace mosaic::loader
