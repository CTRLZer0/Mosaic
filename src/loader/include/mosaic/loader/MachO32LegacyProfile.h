/*
 * Mosaic — historical ARM32 iOS Mach-O profile validation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * The Legacy32 personality targets the final 32-bit iOS generation (10.3.x).
 * Modern Mach-O relocation formats that post-date that environment are rejected
 * explicitly instead of being silently interpreted as historical dyld state.
 */
#pragma once

#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::loader {

class MachO32LegacyProfile {
public:
    static core::Status validate(const std::string& path,
                                 const ImageInfo& image);
};

}  // namespace mosaic::loader
