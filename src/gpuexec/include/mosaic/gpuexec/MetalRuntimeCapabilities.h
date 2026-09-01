/*
 * Mosaic — multi-Metal runtime capabilities
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: official-API capability model for Metal generations that may coexist
 * in one process. API/family availability is kept separate from whether a given
 * submission transport is already wired for real XEC compute.
 */
#pragma once

#include <string>

namespace mosaic::gpuexec {

struct MetalRuntimeCapabilities {
    bool classicMetalAPI = false;
    bool metal3Family = false;
    bool metal4API = false;
    bool metal4Family = false;

    bool classicXECSubmission = false;
    bool metal4XECSubmission = false;

    bool metal4GroupedCommit = false;
    bool metal4ReusableCommandBuffers = false;
    bool metal4ReusableCommandAllocators = false;

    std::string deviceName;
};

/// Returns a side-effect-light capability snapshot derived only from documented
/// Metal APIs. It does not create command queues, compile shaders or submit work.
[[nodiscard]] MetalRuntimeCapabilities queryMetalRuntimeCapabilities();

}  // namespace mosaic::gpuexec
