/*
 * Mosaic — shared AOT artifact preparation lifecycle.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: architecture-neutral cache validation, source stamping, atomic
 * publication and metadata lifecycle for pre-execution AOT artifacts.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

#include <mosaic/core/Status.h>

namespace mosaic::aot {

using AOTArtifactValidator =
    std::function<bool(const std::filesystem::path& artifactPath)>;
using AOTArtifactBuilder = std::function<core::Status(
    const std::string& executablePath,
    const std::filesystem::path& unpublishedArtifactPath)>;
using AOTArtifactFreshnessProvider = std::function<core::Status(
    const std::string& executablePath,
    std::string& producerToken)>;

struct AOTArtifactPreparationSpec {
    std::filesystem::path relativeImagePath;
    std::filesystem::path relativeMetadataPath;
    uint32_t formatVersion = 0;
    AOTArtifactValidator validateArtifact;
    AOTArtifactBuilder buildArtifact;
    /// Optional deterministic cache dependency token. Producers whose output
    /// depends on additional source files can include them without replacing
    /// the shared source-stamp/publication lifecycle.
    AOTArtifactFreshnessProvider freshnessProvider;
};

struct AOTArtifactPreparationResult {
    std::string imagePath;
    bool generated = false;
};

/// Shared preparation transaction used by every AOT producer.
///
/// The producer only writes a complete artifact to the unpublished path. This
/// service owns bundle inspection, source stamping, cache validation, same-dir
/// atomic publication and metadata publication. Runtime execution is never part
/// of this contract, so it cannot become a JIT/on-demand code-generation path.
class AOTArtifactPreparationService {
public:
    core::Status ensureForBundle(const std::string& bundlePath,
                                 const AOTArtifactPreparationSpec& spec,
                                 AOTArtifactPreparationResult& result) const;
};

}  // namespace mosaic::aot
