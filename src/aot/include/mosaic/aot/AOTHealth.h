/*
 * Mosaic — AOT image health diagnostics.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: read-only health classification for bundle-local Mosaic AOT images.
 * Changelog:
 * - 2026-08-30: initial health report and stale/corrupt/incomplete detection.
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <mosaic/aot/AOTImage.h>
#include <mosaic/core/Status.h>

namespace mosaic::aot {

enum class AOTHealthState : uint8_t {
    Ready,
    Missing,
    Stale,
    Corrupt,
    Incompatible,
    Incomplete,
};

struct AOTHealthReport {
    AOTHealthState state = AOTHealthState::Missing;
    std::string bundlePath;
    std::string executablePath;
    std::string imagePath;
    std::string metadataPath;
    std::string reason;
    uint64_t imageFileSize = 0;
    AOTHeader header;
    uint64_t segmentCount = 0;
    uint64_t temporaryArtifactCount = 0;
};

class AOTHealthInspector {
public:
    /// Inspects only. It never regenerates or mutates the application bundle.
    core::Status inspectBundle(const std::string& bundlePath, AOTHealthReport& report) const;
};

const char* aotHealthStateName(AOTHealthState state) noexcept;

}  // namespace mosaic::aot
