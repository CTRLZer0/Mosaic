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
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/dbt/TranslatedAOT.h>
#include <mosaic/dbt/TranslationProfile.h>
#include <mosaic/loader/MachOCodeDiscovery.h>
#include <mosaic/loader/MappedImage.h>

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
    core::Status compileMachO(const std::string& executablePath,
                              const std::string& outputPath,
                              X86AOTCompileReport& report) const;

    core::Status compileMachOUnpublished(const std::string& executablePath,
                                         const std::string& unpublishedPath,
                                         X86AOTCompileReport& report) const;

    core::Status compileMachOImageUnpublished(const std::string& imagePath,
                                              const std::string& unpublishedPath,
                                              TranslatedAOTImageRole role,
                                              X86AOTCompileReport& report) const;

    core::Status compileMachOImageUnpublished(const std::string& imagePath,
                                              const std::string& unpublishedPath,
                                              TranslatedAOTImageRole role,
                                              uint64_t guestLoadAddress,
                                              X86AOTCompileReport& report) const;

    core::Status compileMappedImageUnpublished(const loader::MappedImage& image,
                                               const std::string& unpublishedPath,
                                               TranslatedAOTImageRole role,
                                               X86AOTCompileReport& report) const;

    /// Graph preparation may discover code before applying destructive chained
    /// fixups, then pass those immutable seed addresses to the relocated image.
    /// This avoids reparsing already-consumed dyld pointer chains.
    core::Status compileMappedImageUnpublished(
        const loader::MappedImage& image,
        const std::vector<loader::MachOCodeSeed>& staticSeeds,
        const loader::MachOCodeDiscoveryReport& discoveryReport,
        const std::string& unpublishedPath,
        TranslatedAOTImageRole role,
        X86AOTCompileReport& report) const;
};

}  // namespace mosaic::dbt
