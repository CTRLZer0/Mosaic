/*
 * Mosaic — Mach-O dependency-graph symbol resolution.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: resolves imported symbols through a prebuilt Mach-O dependency graph
 * without embedding AOT, guest-ISA or runtime policy.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/loader/ChainedFixups.h>
#include <mosaic/loader/MachODependencyGraph.h>

namespace mosaic::loader {

enum class MachOSymbolTargetKind : uint8_t {
    PrivateImage,
    ExternalSystem,
    Unresolved,
};

struct MachOSymbolResolution {
    MachOSymbolTargetKind kind = MachOSymbolTargetKind::Unresolved;
    std::optional<size_t> imageIndex;
    uint64_t targetAddress = 0;
    std::string symbolName;
    std::string installName;
};

class MachOGraphSymbolResolver {
public:
    /// `guestLoadAddresses` is indexed exactly like graph.nodes and contains
    /// each image's final pre-launch guest base.
    core::Status resolve(const MachODependencyGraphResult& graph,
                         const std::vector<uint64_t>& guestLoadAddresses,
                         size_t importerIndex,
                         const ImportedSymbol& imported,
                         MachOSymbolResolution& out) const;
};

}  // namespace mosaic::loader
