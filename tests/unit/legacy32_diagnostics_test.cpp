/*
 * Mosaic — AOT32 provenance/diagnostic contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32Diagnostics.h>

#include <cassert>
#include <string>
#include <vector>

using namespace mosaic::legacy32;

int main() {
    AOT32CompiledGraph graph;
    graph.entry = {0x1000U, AOT32BlockMode::Thumb};
    AOT32CompiledBlock entry;
    entry.key = graph.entry;
    graph.blocks.push_back(entry);
    AOT32CompiledBlock cfg;
    cfg.key = {0x1100U, AOT32BlockMode::Thumb};
    graph.blocks.push_back(cfg);

    std::vector<AOT32BlockKey> seeds = {
        {0x1200U, AOT32BlockMode::Thumb},
        {0x1200U, AOT32BlockMode::Thumb},
        {0x1200U, AOT32BlockMode::Arm},
    };
    std::vector<AOT32SeedProvenanceRecord> records;
    AOT32Diagnostics::recordSeedRange(seeds, 0U, 1U,
                                      AOT32SeedSource::FunctionStart,
                                      1U, "/Frameworks/A", records);
    AOT32Diagnostics::recordSeedRange(seeds, 1U, 2U,
                                      AOT32SeedSource::Export,
                                      1U, "/Frameworks/A", records);
    AOT32Diagnostics::recordSeedRange(seeds, 2U, 3U,
                                      AOT32SeedSource::ObjectiveCIMP,
                                      1U, "/Frameworks/A", records);
    AOT32Diagnostics::completeGraphProvenance(graph, records);

    bool sawEntry = false;
    bool sawCFG = false;
    for (const auto& record : records) {
        sawEntry |= record.source == AOT32SeedSource::Entry &&
                    record.key.guestPC == 0x1000U;
        sawCFG |= record.source == AOT32SeedSource::ControlFlow &&
                  record.key.guestPC == 0x1100U;
    }
    assert(sawEntry);
    assert(sawCFG);

    const std::string diagnostic = AOT32Diagnostics::unresolvedIndirectTarget(
        0x10F0U, 0x1201U, records);
    assert(diagnostic.find("source=0x000010f0") != std::string::npos);
    assert(diagnostic.find("raw=0x00001201") != std::string::npos);
    assert(diagnostic.find("canonical=0x00001200") != std::string::npos);
    assert(diagnostic.find("mode=thumb") != std::string::npos);
    assert(diagnostic.find("function-start") != std::string::npos);
    assert(diagnostic.find("export") != std::string::npos);
    assert(diagnostic.find("objc-imp") != std::string::npos);
    return 0;
}
