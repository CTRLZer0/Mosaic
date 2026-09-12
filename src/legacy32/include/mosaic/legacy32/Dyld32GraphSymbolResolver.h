/*
 * Mosaic — ARM32 dyld graph symbol resolution.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic Legacy32 implementation. Guest-image resolution uses only
 * metadata and predetermined slides. Historical iOS platform edges may opt into
 * a caller-supplied virtual import resolver; the core never consults host dyld.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/Dyld32Binder.h>
#include <mosaic/legacy32/Dyld32DependencyGraph.h>

namespace mosaic::legacy32 {

struct Dyld32ImageRuntimeLayout {
    int64_t slide = 0;
};

using Dyld32ExternalSymbolResolver = std::function<core::Status(
    std::string_view installName,
    const Dyld32BindRequest& request,
    uint32_t& runtimeAddress)>;

class Dyld32GraphSymbolResolver {
public:
    // Resolves a classic bind request relative to `fromNode`. Layout count must
    // exactly match graph.nodes so every guest image has an explicit slide.
    // Unresolved weak imports resolve to zero; unresolved strong imports fail.
    // Platform dependency edges are resolved only through `externalResolver`.
    static core::Status resolve(
        const Dyld32DependencyGraph& graph,
        std::span<const Dyld32ImageRuntimeLayout> layouts,
        size_t fromNode,
        const Dyld32BindRequest& request,
        uint32_t& runtimeAddress,
        const Dyld32ExternalSymbolResolver& externalResolver = {});
};

}  // namespace mosaic::legacy32
