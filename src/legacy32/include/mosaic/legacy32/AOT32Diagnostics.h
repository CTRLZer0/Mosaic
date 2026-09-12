/*
 * Mosaic — Legacy32 AOT diagnostics and seed provenance.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/legacy32/AOT32GraphBuilder.h>
#include <mosaic/legacy32/AOT32Image.h>

namespace mosaic::legacy32 {

enum class AOT32SeedSource : uint8_t {
    Entry,
    Caller,
    ControlFlow,
    FunctionStart,
    Export,
    ModuleInitializer,
    ObjectiveCIMP,
    FunctionPointerSection,
};

struct AOT32SeedProvenanceRecord {
    AOT32BlockKey key;
    AOT32SeedSource source = AOT32SeedSource::Caller;
    size_t imageIndex = 0;
    std::string imagePath;
};

class AOT32Diagnostics {
public:
    static std::string_view sourceName(AOT32SeedSource source);

    // Adds provenance for [begin,end) from the current seed vector. Duplicate
    // block keys are intentionally preserved here because multiple independent
    // metadata sources are useful diagnostic evidence even though graph build
    // deduplicates them for execution.
    static void recordSeedRange(std::span<const AOT32BlockKey> seeds,
                                size_t begin,
                                size_t end,
                                AOT32SeedSource source,
                                size_t imageIndex,
                                std::string_view imagePath,
                                std::vector<AOT32SeedProvenanceRecord>& records);

    // Adds CFG-only provenance for compiled blocks not already represented by
    // a static source. Entry always receives an explicit Entry record.
    static void completeGraphProvenance(
        const AOT32CompiledGraph& graph,
        std::vector<AOT32SeedProvenanceRecord>& records);

    // Human-readable failure used when immutable dispatch cannot resolve an
    // indirect target. No runtime translation or recovery is attempted.
    static std::string unresolvedIndirectTarget(
        uint32_t sourcePC,
        uint32_t rawTarget,
        std::span<const AOT32SeedProvenanceRecord> records);
};

}  // namespace mosaic::legacy32
