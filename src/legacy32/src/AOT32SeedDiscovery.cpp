/*
 * Mosaic — static AOT32 target discovery.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32SeedDiscovery.h>

#include <cstdint>
#include <limits>

namespace mosaic::legacy32 {

core::Status AOT32SeedDiscovery::appendFunctionStarts(
    const loader::ImageInfo& image,
    std::vector<AOT32BlockKey>& seeds) {
    if (!loader::is32BitArchitecture(image.architecture)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "AOT32 function-start seeds require an ARM32 image");
    }

    if (image.functionStarts.size() >
        std::numeric_limits<size_t>::max() - seeds.size()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "AOT32 function-start seed count overflows host size_t");
    }
    seeds.reserve(seeds.size() + image.functionStarts.size());

    for (const auto& function : image.functionStarts) {
        if (function.address > std::numeric_limits<uint32_t>::max()) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "AOT32 function-start seed exceeds 32-bit guest range");
        }
        const uint32_t pc = static_cast<uint32_t>(function.address);
        const AOT32BlockMode mode = function.thumb ? AOT32BlockMode::Thumb
                                                   : AOT32BlockMode::Arm;
        const uint32_t alignment = mode == AOT32BlockMode::Thumb ? 2U : 4U;
        if ((pc & (alignment - 1U)) != 0) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "AOT32 function-start seed is misaligned for its mode");
        }
        seeds.push_back({pc, mode});
    }
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
