/*
 * Mosaic — Legacy32 signed AOT carrier.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. Builds a minimal ARM64 Mach-O dylib whose only
 * executable payload is the immutable pretranslated AOT32 code blob. The file
 * is unsigned here; the mobile preparation layer applies the existing Mosaic
 * signing pipeline before the carrier can be staged into a runner slot.
 */
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

struct AOT32CarrierLayout {
    uint32_t codeFileOffset = 0;
    uint32_t codeSize = 0;
    uint32_t linkeditFileOffset = 0;
};

class AOT32Carrier {
public:
    static constexpr uint32_t kCodeAlignment = 0x4000U;

    static core::Status build(std::span<const uint8_t> translatedCode,
                              std::vector<uint8_t>& machO,
                              AOT32CarrierLayout* layout = nullptr);
};

}  // namespace mosaic::legacy32
