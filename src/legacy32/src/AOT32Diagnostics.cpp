/*
 * Mosaic — Legacy32 AOT diagnostics and seed provenance.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AOT32Diagnostics.h>

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <string>
#include <unordered_set>

namespace mosaic::legacy32 {
namespace {

uint64_t packed(AOT32BlockKey key) {
    return (static_cast<uint64_t>(key.guestPC) << 1U) |
           (key.mode == AOT32BlockMode::Thumb ? 1U : 0U);
}

AOT32BlockKey canonicalTarget(uint32_t raw) {
    if ((raw & 1U) != 0U) return {raw & ~1U, AOT32BlockMode::Thumb};
    return {raw, AOT32BlockMode::Arm};
}

}  // namespace

std::string_view AOT32Diagnostics::sourceName(AOT32SeedSource source) {
    switch (source) {
        case AOT32SeedSource::Entry: return "entry";
        case AOT32SeedSource::Caller: return "caller";
        case AOT32SeedSource::ControlFlow: return "cfg";
        case AOT32SeedSource::FunctionStart: return "function-start";
        case AOT32SeedSource::Export: return "export";
        case AOT32SeedSource::SymbolStub: return "symbol-stub";
        case AOT32SeedSource::ModuleInitializer: return "initializer";
        case AOT32SeedSource::ObjectiveCIMP: return "objc-imp";
        case AOT32SeedSource::FunctionPointerSection: return "function-pointer-section";
    }
    return "unknown";
}

void AOT32Diagnostics::recordSeedRange(
    std::span<const AOT32BlockKey> seeds,
    size_t begin,
    size_t end,
    AOT32SeedSource source,
    size_t imageIndex,
    std::string_view imagePath,
    std::vector<AOT32SeedProvenanceRecord>& records) {
    if (begin > end || end > seeds.size()) return;
    records.reserve(records.size() + (end - begin));
    for (size_t index = begin; index < end; ++index) {
        AOT32SeedProvenanceRecord record;
        record.key = seeds[index];
        record.source = source;
        record.imageIndex = imageIndex;
        record.imagePath.assign(imagePath);
        records.push_back(std::move(record));
    }
}

void AOT32Diagnostics::completeGraphProvenance(
    const AOT32CompiledGraph& graph,
    std::vector<AOT32SeedProvenanceRecord>& records) {
    // Entry is explicit even if some metadata source independently found it.
    records.push_back({graph.entry, AOT32SeedSource::Entry, 0U, {}});

    std::unordered_set<uint64_t> known;
    known.reserve(records.size() * 2U + 1U);
    for (const auto& record : records) known.insert(packed(record.key));

    for (const auto& block : graph.blocks) {
        if (known.contains(packed(block.key))) continue;
        records.push_back({block.key, AOT32SeedSource::ControlFlow, 0U, {}});
        known.insert(packed(block.key));
    }
}

std::string AOT32Diagnostics::unresolvedIndirectTarget(
    uint32_t sourcePC,
    uint32_t rawTarget,
    std::span<const AOT32SeedProvenanceRecord> records) {
    const AOT32BlockKey target = canonicalTarget(rawTarget);
    std::ostringstream stream;
    stream << "AOT32 unresolved immutable indirect target: source=0x"
           << std::hex << std::setw(8) << std::setfill('0') << sourcePC
           << " raw=0x" << std::setw(8) << rawTarget
           << " canonical=0x" << std::setw(8) << target.guestPC
           << " mode=" << (target.mode == AOT32BlockMode::Thumb ? "thumb" : "arm");

    size_t samePC = 0U;
    size_t exactEvidence = 0U;
    for (const auto& record : records) {
        if (record.key.guestPC != target.guestPC) continue;
        ++samePC;
        if (record.key.mode == target.mode) ++exactEvidence;
    }
    stream << std::dec << " provenance_exact=" << exactEvidence
           << " provenance_same_pc=" << samePC
           << " total_records=" << records.size();

    if (samePC != 0U) {
        stream << " sources=[";
        bool first = true;
        for (const auto& record : records) {
            if (record.key.guestPC != target.guestPC) continue;
            if (!first) stream << ',';
            first = false;
            stream << sourceName(record.source);
            if (!record.imagePath.empty()) stream << '@' << record.imagePath;
            if (record.key.mode != target.mode) {
                stream << ':' << (record.key.mode == AOT32BlockMode::Thumb ? "thumb" : "arm");
            }
        }
        stream << ']';
    }
    return stream.str();
}

}  // namespace mosaic::legacy32
