/*
 * Mosaic — reusable Mach-O static code discovery.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: derives conservative, pre-execution code-entry candidates from a
 * materialized Mach-O image. Consumers may be AOT translators, analyzers or
 * diagnostics; no guest ISA or execution policy is embedded here.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::loader {

class MappedImage;

enum class MachOCodeSeedSource : uint32_t {
    EntryPoint = 1U << 0U,
    Export = 1U << 1U,
    ExportResolver = 1U << 2U,
    FunctionStart = 1U << 3U,
    InitializerPointer = 1U << 4U,
    InitializerOffset = 1U << 5U,
    FixupRebase = 1U << 6U,
};

struct MachOCodeSeed {
    /// Preferred (unslid) guest VM address.
    uint64_t address = 0;
    /// Bitwise OR of MachOCodeSeedSource values when several metadata surfaces
    /// identify the same target.
    uint32_t sources = 0;
};

struct MachOCodeDiscoveryReport {
    size_t entryPointSeeds = 0;
    size_t exportSeeds = 0;
    size_t exportResolverSeeds = 0;
    size_t functionStartSeeds = 0;
    size_t initializerPointerSeeds = 0;
    size_t initializerOffsetSeeds = 0;
    size_t fixupRebaseSeeds = 0;
    size_t rejectedCandidates = 0;
};

struct MachOCodeDiscoveryOptions {
    /// Chained/legacy fixup streams are consumable only before relocation.
    /// Disable this when inspecting an image whose fixups were already applied;
    /// exports, function starts and initializer sections remain discoverable.
    bool includeFixupRebases = true;
};

class MachOCodeDiscovery {
public:
    core::Status discover(const MappedImage& image,
                          std::vector<MachOCodeSeed>& seeds,
                          MachOCodeDiscoveryReport* report = nullptr) const;

    core::Status discover(const MappedImage& image,
                          const MachOCodeDiscoveryOptions& options,
                          std::vector<MachOCodeSeed>& seeds,
                          MachOCodeDiscoveryReport* report = nullptr) const;
};

}  // namespace mosaic::loader
