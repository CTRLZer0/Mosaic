/*
 * Mosaic — x86-64 Ahead-of-Time compiler frontend.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Mach-O/Darwin personality over the generic x86-64 translation core.
 * A future ELF/Linux frontend can reuse the decoder, block compiler and AOT
 * container without importing Mach-O policy into those layers.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/dbt/TranslationProfile.h>

namespace mosaic::dbt {

struct X86AOTCompileReport {
    size_t translatedBlocks = 0;
    uint64_t translatedGuestBytes = 0;
    uint64_t emittedHostBytes = 0;
    size_t unresolvedDirectTargets = 0;

    size_t staticSeedCount = 0;
    size_t functionStartSeedCount = 0;
    size_t initializerSeedCount = 0;
    size_t fixupRebaseSeedCount = 0;
    size_t rejectedStaticSeeds = 0;
};

class X86AOTCompiler {
public:
    /// Standalone convenience entry point. Publishes the final artifact
    /// atomically and is primarily used by host tools.
    core::Status compileMachO(const std::string& executablePath,
                              const std::string& outputPath,
                              X86AOTCompileReport& report) const;

    /// Producer entry point for Mosaic's shared AOT preparation lifecycle.
    /// Writes and validates a complete artifact at `unpublishedPath`, but does
    /// not rename/publish it. The caller owns the publication transaction.
    core::Status compileMachOUnpublished(const std::string& executablePath,
                                         const std::string& unpublishedPath,
                                         X86AOTCompileReport& report) const;
};

}  // namespace mosaic::dbt
