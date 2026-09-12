/*
 * Mosaic — AOT32 graph linker.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. See docs/legacy32/PROVENANCE.md.
 */
#pragma once

#include <cstdint>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/AOT32GraphBuilder.h>
#include <mosaic/legacy32/AOT32Image.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::legacy32 {

struct AOT32LinkConfig {
    loader::Architecture sourceArchitecture = loader::Architecture::Armv7;
    uint32_t guestPreferredBase = 0;
};

class AOT32Linker {
public:
    static core::Status link(const AOT32CompiledGraph& graph,
                             const AOT32RegisterMap& registers,
                             const AOT32LinkConfig& config,
                             AOT32Artifact& out);
};

}  // namespace mosaic::legacy32
