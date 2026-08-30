/*
 * Mosaic — graphics presentation transport registry.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: deterministic presentation/cross-process transport selection.
 * Changelog:
 * - 2026-08-30: initial transport capability model and ranking.
 */
#include <mosaic/graphics/PresentationBridge.h>

#include <algorithm>
#include <array>
#include <limits>

namespace mosaic::graphics {
namespace {

constexpr std::array<PresentationTransport, 5> kTransports = {
    PresentationTransport::MetalLayer,
    PresentationTransport::IOSurface,
    PresentationTransport::DirectLayer,
    PresentationTransport::CPUReadback,
    PresentationTransport::Headless,
};

PresentationCapabilities capabilitiesFor(PresentationTransport transport) noexcept {
    switch (transport) {
        case PresentationTransport::MetalLayer:
            return {
                .gpuBacked = true,
                .crossProcess = false,
                .zeroCopy = true,
                .lowLatency = true,
            };
        case PresentationTransport::IOSurface:
            return {
                .gpuBacked = true,
                .crossProcess = true,
                .zeroCopy = true,
                .lowLatency = true,
            };
        case PresentationTransport::DirectLayer:
            return {
                .gpuBacked = true,
                .crossProcess = false,
                .zeroCopy = true,
                .lowLatency = true,
            };
        case PresentationTransport::CPUReadback:
            return {
                .gpuBacked = false,
                .crossProcess = true,
                .zeroCopy = false,
                .lowLatency = false,
                .diagnostic = true,
            };
        case PresentationTransport::Headless:
            return {
                .gpuBacked = false,
                .crossProcess = false,
                .zeroCopy = true,
                .lowLatency = true,
            };
    }
    return {};
}

int priorityFor(PresentationTransport transport) noexcept {
    switch (transport) {
        case PresentationTransport::IOSurface: return 100;
        case PresentationTransport::MetalLayer: return 95;
        case PresentationTransport::DirectLayer: return 90;
        case PresentationTransport::CPUReadback: return 20;
        case PresentationTransport::Headless: return 0;
    }
    return std::numeric_limits<int>::min();
}

int score(const PresentationInfo& info, const PresentationRequirements& requirements) noexcept {
    int result = info.priority;
    if (requirements.preferZeroCopy && info.capabilities.zeroCopy) result += 30;
    if (requirements.preferLowLatency && info.capabilities.lowLatency) result += 20;
    if (requirements.requireCrossProcess && info.capabilities.crossProcess) result += 40;
    if (info.capabilities.diagnostic) result -= 30;
    return result;
}

}  // namespace

PresentationInfo PresentationBridge::transportInfo(PresentationTransport transport) {
    bool available = false;
    switch (transport) {
        case PresentationTransport::MetalLayer:
            available = nativeMetalLayerAvailable();
            break;
        case PresentationTransport::IOSurface:
            available = nativeIOSurfaceAvailable();
            break;
        case PresentationTransport::DirectLayer:
            available = nativeDirectLayerAvailable();
            break;
        case PresentationTransport::CPUReadback:
        case PresentationTransport::Headless:
            available = true;
            break;
    }
    return {
        .transport = transport,
        .name = transportName(transport),
        .available = available,
        .priority = priorityFor(transport),
        .capabilities = capabilitiesFor(transport),
    };
}

std::vector<PresentationInfo> PresentationBridge::enumerateTransports() {
    std::vector<PresentationInfo> result;
    result.reserve(kTransports.size());
    for (const auto transport : kTransports) result.push_back(transportInfo(transport));
    return result;
}

bool PresentationBridge::transportSatisfies(
    PresentationTransport transport,
    const PresentationRequirements& requirements) {
    const auto info = transportInfo(transport);
    if (!info.available) return false;
    if (transport == PresentationTransport::CPUReadback && !requirements.allowCPUReadback) {
        return false;
    }
    if (transport == PresentationTransport::Headless && !requirements.allowHeadless) {
        return false;
    }
    if (requirements.requireGPU && !info.capabilities.gpuBacked) return false;
    if (requirements.requireCrossProcess && !info.capabilities.crossProcess) return false;
    return true;
}

std::vector<PresentationTransport> PresentationBridge::rankTransports(
    const PresentationRequirements& requirements) {
    struct Candidate {
        PresentationTransport transport;
        int value;
    };
    std::vector<Candidate> candidates;
    candidates.reserve(kTransports.size());
    for (const auto& info : enumerateTransports()) {
        if (!transportSatisfies(info.transport, requirements)) continue;
        candidates.push_back({info.transport, score(info, requirements)});
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& left, const Candidate& right) {
                         if (left.value != right.value) return left.value > right.value;
                         return static_cast<uint32_t>(left.transport) <
                                static_cast<uint32_t>(right.transport);
                     });
    std::vector<PresentationTransport> result;
    result.reserve(candidates.size());
    for (const auto& candidate : candidates) result.push_back(candidate.transport);
    return result;
}

std::optional<PresentationTransport> PresentationBridge::selectTransport(
    const PresentationRequirements& requirements) {
    const auto ranked = rankTransports(requirements);
    return ranked.empty()
        ? std::nullopt
        : std::optional<PresentationTransport>(ranked.front());
}

std::string_view PresentationBridge::transportName(PresentationTransport transport) noexcept {
    switch (transport) {
        case PresentationTransport::MetalLayer: return "metal-layer";
        case PresentationTransport::IOSurface: return "iosurface";
        case PresentationTransport::DirectLayer: return "direct-layer";
        case PresentationTransport::CPUReadback: return "cpu-readback";
        case PresentationTransport::Headless: return "headless";
    }
    return "unknown";
}

#if !defined(__APPLE__)
bool PresentationBridge::nativeMetalLayerAvailable() { return false; }
bool PresentationBridge::nativeIOSurfaceAvailable() { return false; }
bool PresentationBridge::nativeDirectLayerAvailable() { return false; }
#endif

}  // namespace mosaic::graphics
