/*
 * Mosaic — graphics presentation transport registry.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: separates rendering backend selection from frame presentation and
 * cross-process transport policy.
 * Changelog:
 * - 2026-08-30: initial presentation transport abstraction.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace mosaic::graphics {

enum class PresentationTransport : uint8_t {
    MetalLayer = 0,
    IOSurface = 1,
    DirectLayer = 2,
    CPUReadback = 3,
    Headless = 4,
};

struct PresentationCapabilities {
    bool gpuBacked = false;
    bool crossProcess = false;
    bool zeroCopy = false;
    bool lowLatency = false;
    bool supportsResize = true;
    bool diagnostic = false;
};

struct PresentationInfo {
    PresentationTransport transport = PresentationTransport::Headless;
    std::string_view name;
    bool available = false;
    int priority = 0;
    PresentationCapabilities capabilities;
};

struct PresentationRequirements {
    bool requireGPU = false;
    bool requireCrossProcess = false;
    bool preferZeroCopy = true;
    bool preferLowLatency = true;
    bool allowCPUReadback = true;
    bool allowHeadless = false;
};

class PresentationBridge {
public:
    static PresentationInfo transportInfo(PresentationTransport transport);
    static std::vector<PresentationInfo> enumerateTransports();
    static std::vector<PresentationTransport> rankTransports(
        const PresentationRequirements& requirements);
    static std::optional<PresentationTransport> selectTransport(
        const PresentationRequirements& requirements);

    static bool transportSatisfies(PresentationTransport transport,
                                   const PresentationRequirements& requirements);
    static std::string_view transportName(PresentationTransport transport) noexcept;

    // Apple platform probes live beside the rendering provider probes so the
    // portable policy layer does not import Objective-C frameworks.
    static bool nativeMetalLayerAvailable();
    static bool nativeIOSurfaceAvailable();
    static bool nativeDirectLayerAvailable();
};

}  // namespace mosaic::graphics
