/*
 * Mosaic — SwiftUI bootstrap planning.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: determines whether a SwiftUI guest can reuse Mosaic's existing
 * presentation, scene, input and lifecycle backends without a parallel stack.
 * Changelog:
 * - 2026-08-30: validate SwiftUI/AppKit facade availability through ShimRegistry.
 * - 2026-08-30: initial shared-backend SwiftUI bootstrap policy.
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <mosaic/compatibility/ShimRegistry.h>
#include <mosaic/compatibility/SwiftRuntimeInspector.h>

namespace mosaic::runtime {

enum class SwiftUIBootstrapDisposition : uint8_t {
    NotRequired,
    NativeAugmentedFacade,
    NativeAugmentedWithAppKit,
    Unsupported,
};

enum class SwiftUIPresentationBackend : uint8_t {
    None,
    SharedMetalSurface,
};

enum class SwiftUISceneBackend : uint8_t {
    None,
    WindowServerWorkspace,
};

enum class SwiftUIInputBackend : uint8_t {
    None,
    SharedInputTransport,
};

enum class SwiftUILifecycleBackend : uint8_t {
    None,
    ApplicationSessionManager,
};

struct SwiftUIBootstrapCapabilities {
    bool hostSwiftUI = true;
    bool sharedMetalSurface = true;
    bool sceneCoordinator = true;
    bool inputTransport = true;
    bool lifecycleManager = true;
    bool appKitCompatibility = true;
};

struct SwiftUIBootstrapPlan {
    SwiftUIBootstrapDisposition disposition = SwiftUIBootstrapDisposition::NotRequired;
    SwiftUIPresentationBackend presentation = SwiftUIPresentationBackend::None;
    SwiftUISceneBackend scenes = SwiftUISceneBackend::None;
    SwiftUIInputBackend input = SwiftUIInputBackend::None;
    SwiftUILifecycleBackend lifecycle = SwiftUILifecycleBackend::None;
    bool ready = true;
    bool strictVersionGate = false;
    bool appKitInterop = false;
    std::vector<std::string> blockers;
};

/// Pure policy object. It owns no windows, surfaces, runner leases or input
/// buffers; those stay authoritative in the existing Mosaic subsystems.
class SwiftUIBootstrapPlanner {
public:
    SwiftUIBootstrapPlan plan(
        const compatibility::SwiftRuntimeProfile& profile,
        const SwiftUIBootstrapCapabilities& capabilities = {}) const;

    /// Registry-aware path used by product/runtime callers. This validates the
    /// same PR #19 shim route that Mach-O rewriting consumes, so bootstrap and
    /// dependency patching cannot silently drift into separate policy stores.
    SwiftUIBootstrapPlan plan(
        const compatibility::SwiftRuntimeProfile& profile,
        const compatibility::ShimRegistry& registry,
        const SwiftUIBootstrapCapabilities& capabilities = {}) const;
};

const char* swiftUIBootstrapDispositionName(SwiftUIBootstrapDisposition value) noexcept;

}  // namespace mosaic::runtime
