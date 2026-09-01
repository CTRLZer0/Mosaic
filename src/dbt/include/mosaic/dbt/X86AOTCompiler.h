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
#include <mosaic/dbt/TranslatedAOT.h>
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
    /// Standalone executable convenience entry point. Publishes the final
    /// artifact atomically and is primarily used by host tools.
    core::Status compileMachO(const std::string& executablePath,
                              const std::string& outputPath,
                              X86AOTCompileReport& report) const;

    /// Producer entry point for Mosaic's shared AOT preparation lifecycle.
    core::Status compileMachOUnpublished(const std::string& executablePath,
                                         const std::string& unpublishedPath,
                                         X86AOTCompileReport& report) const;

    /// Generic per-image entry point used by dependency-graph preparation.
    /// Library images intentionally have no launch entry point; their exported
    /// and statically discovered code is still compiled before guest launch.
    core::Status compileMachOImageUnpublished(const std::string& imagePath,
                                              const std::string& unpublishedPath,
                                              TranslatedAOTImageRole role,
                                              X86AOTCompileReport& report) const;
};

}  // namespace mosaic::dbt
