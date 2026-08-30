/*
 * Mosaic — SwiftUI bootstrap planning.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: fail-closed policy for routing SwiftUI guests through existing
 * Mosaic backends instead of creating a second presentation/runtime stack.
 * Changelog:
 * - 2026-08-30: bind facade readiness to the shared ShimRegistry route.
 * - 2026-08-30: initial shared-backend SwiftUI bootstrap policy.
 */
#include <mosaic/runtime/SwiftUIBootstrap.h>

#include <utility>

namespace mosaic::runtime {
namespace {

void block(SwiftUIBootstrapPlan& plan, std::string message) {
    plan.ready = false;
    plan.disposition = SwiftUIBootstrapDisposition::Unsupported;
    plan.blockers.push_back(std::move(message));
}

bool matureRoute(const compatibility::ShimDescriptor* descriptor) {
    if (descriptor == nullptr || descriptor->runtimeInstallName.empty()) return false;
    if (descriptor->maturity != compatibility::ShimMaturity::Implemented &&
        descriptor->maturity != compatibility::ShimMaturity::FunctionalSubset) {
        return false;
    }
    return descriptor->implementation == compatibility::ShimImplementation::NativeAugmented ||
           descriptor->implementation == compatibility::ShimImplementation::MosaicReimplementation;
}

}  // namespace

SwiftUIBootstrapPlan SwiftUIBootstrapPlanner::plan(
    const compatibility::SwiftRuntimeProfile& profile,
    const SwiftUIBootstrapCapabilities& capabilities) const {
    SwiftUIBootstrapPlan result;
    if (!profile.usesSwiftUI) return result;

    result.ready = true;
    result.strictVersionGate = profile.requiresStrictVersionGate;
    result.appKitInterop = profile.usesAppKitInterop;
    result.disposition = profile.usesAppKitInterop
        ? SwiftUIBootstrapDisposition::NativeAugmentedWithAppKit
        : SwiftUIBootstrapDisposition::NativeAugmentedFacade;
    result.presentation = SwiftUIPresentationBackend::SharedMetalSurface;
    result.scenes = SwiftUISceneBackend::WindowServerWorkspace;
    result.input = SwiftUIInputBackend::SharedInputTransport;
    result.lifecycle = SwiftUILifecycleBackend::ApplicationSessionManager;

    if (!capabilities.hostSwiftUI) {
        block(result, "host SwiftUI framework is unavailable");
    }
    if (!capabilities.sharedMetalSurface) {
        block(result, "shared Metal/IOSurface presentation backend is unavailable");
    }
    if (!capabilities.sceneCoordinator) {
        block(result, "WindowServer/Workspace SwiftUI scene coordinator is unavailable");
    }
    if (!capabilities.inputTransport) {
        block(result, "generation-bound guest input transport is unavailable");
    }
    if (!capabilities.lifecycleManager) {
        block(result, "ApplicationSessionManager lifecycle backend is unavailable");
    }
    if (profile.usesAppKitInterop && !capabilities.appKitCompatibility) {
        block(result, "SwiftUI guest requires AppKit interoperability but AppKitCompat is unavailable");
    }

    // Private Swift implementation frameworks are not treated as portable API.
    // They require an explicitly versioned/verified compatibility route before
    // a guest is allowed to execute against a different Apple platform image.
    for (const auto& framework : profile.privateFrameworkDependencies) {
        block(result, "private SwiftUI implementation dependency requires verified routing: " +
                          framework);
    }

    return result;
}

SwiftUIBootstrapPlan SwiftUIBootstrapPlanner::plan(
    const compatibility::SwiftRuntimeProfile& profile,
    const compatibility::ShimRegistry& registry,
    const SwiftUIBootstrapCapabilities& capabilities) const {
    auto result = plan(profile, capabilities);
    if (!profile.usesSwiftUI) return result;

    const auto* swiftUI = registry.resolve("SwiftUI");
    if (!matureRoute(swiftUI) ||
        swiftUI->implementation != compatibility::ShimImplementation::NativeAugmented) {
        block(result,
              "shared ShimRegistry has no mature NativeAugmented SwiftUI facade route");
    }

    if (profile.usesAppKitInterop) {
        const auto* appKit = registry.resolve("AppKit");
        if (!matureRoute(appKit)) {
            block(result,
                  "shared ShimRegistry has no mature AppKit interoperability route");
        }
    }
    return result;
}

const char* swiftUIBootstrapDispositionName(SwiftUIBootstrapDisposition value) noexcept {
    switch (value) {
        case SwiftUIBootstrapDisposition::NotRequired: return "not-required";
        case SwiftUIBootstrapDisposition::NativeAugmentedFacade: return "native-augmented-facade";
        case SwiftUIBootstrapDisposition::NativeAugmentedWithAppKit:
            return "native-augmented-with-appkit";
        case SwiftUIBootstrapDisposition::Unsupported: return "unsupported";
    }
    return "unknown";
}

}  // namespace mosaic::runtime
