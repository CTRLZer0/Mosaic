/*
 * Mosaic — ARM32 Mach-O function-start metadata.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded LC_FUNCTION_STARTS decoding for pre-seeding AOT32 control
 * flow. Implementation follows the public Mach-O/dyld format; no execution
 * backend code is derived from another project.
 */
#pragma once

#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::loader {

class MachO32FunctionStarts {
public:
    // `image` must already have been produced by MachO32Inspector. The method
    // preserves all existing metadata and replaces only functionStartsData and
    // functionStarts after validating the table against the selected slice.
    static core::Status decode(const std::string& path, ImageInfo& image);
};

}  // namespace mosaic::loader
