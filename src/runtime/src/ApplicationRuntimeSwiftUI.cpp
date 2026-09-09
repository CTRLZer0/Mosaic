/*
 * Mosaic — ApplicationRuntime SwiftUI semantic integration.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: materializes verified Swift/SwiftUI contracts into the existing
 * ApplicationRuntime compatibility-symbol and FrameworkRouter channels.
 * Changelog:
 * - 2026-08-30: let verified public-framework contracts extend FrameworkRouter.
 * - 2026-08-30: initial shared resolver integration.
 */
#include <mosaic/runtime/ApplicationRuntime.h>

#include <dlfcn.h>

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <mosaic/compatibility/SwiftUISymbolRouter.h>

namespace mosaic::runtime {
namespace {

bool swiftTarget(compatibility::SemanticTargetKind kind) noexcept {
    return kind == compatibility::SemanticTargetKind::SwiftRuntimeSymbol ||
           kind == compatibility::SemanticTargetKind::SwiftUISymbol ||
           kind == compatibility::SemanticTargetKind::SwiftMetadata;
}

compatibility::SwiftSymbolDomain domainFor(
    compatibility::SemanticTargetKind kind) noexcept {
    switch (kind) {
        case compatibility::SemanticTargetKind::SwiftRuntimeSymbol:
            return compatibility::SwiftSymbolDomain::Runtime;
        case compatibility::SemanticTargetKind::SwiftMetadata:
            return compatibility::SwiftSymbolDomain::Metadata;
        case compatibility::SemanticTargetKind::SwiftUISymbol:
        default:
            return compatibility::SwiftSymbolDomain::SwiftUI;
    }
}

std::string installNameFor(std::string_view framework) {
    if (framework.starts_with('/')) return std::string(framework);
    if (framework.ends_with(".dylib")) {
        return "/usr/lib/swift/" + std::string(framework);
    }
    return "/System/Library/Frameworks/" + std::string(framework) +
           ".framework/" + std::string(framework);
}

bool publicFrameworkName(std::string_view framework) noexcept {
    return !framework.empty() && !framework.starts_with('/') &&
           !framework.ends_with(".dylib") &&
           framework.find('/') == std::string_view::npos &&
           framework.find('\\') == std::string_view::npos &&
           framework != "." && framework != "..";
}

std::string dlsymName(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return std::string(symbol);
}

}  // namespace

core::Status ApplicationRuntime::configureSwiftUISemantics(
    const compatibility::SemanticContractRegistry& registry,
    SwiftUISemanticConfiguration* out) {
    SwiftUISemanticConfiguration configuration;
    compatibility::SwiftUISymbolRouter semanticRouter(registry);
    std::unordered_map<std::string, std::shared_ptr<void>> openedLibraries;

    for (const auto& contract : registry.snapshot()) {
        if (!swiftTarget(contract.key.kind)) continue;

        const auto route = semanticRouter.route({
            contract.key.framework,
            contract.key.member,
            domainFor(contract.key.kind),
        });
        if (!route.matched || !route.executable) {
            ++configuration.skippedUnverified;
            continue;
        }

        if (route.strategy == compatibility::SemanticStrategy::Unsupported ||
            route.strategy == compatibility::SemanticStrategy::Recipe) {
            // A recipe needs a verified callable trampoline, not a fabricated
            // relocation address. Keep it out of the raw symbol table.
            ++configuration.skippedUnsupported;
            continue;
        }

        if (route.strategy == compatibility::SemanticStrategy::CustomBridge) {
            const auto bridge = compatibilitySymbols_.find(route.implementationId);
            if (bridge == compatibilitySymbols_.end()) {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "SwiftUI semantic bridge is verified but its runtime implementation is not registered");
            }
            compatibilitySymbols_[contract.key.member] = bridge->second;
            ++configuration.registeredSymbols;
            continue;
        }

        if (route.targetFramework.empty() || route.targetSymbol.empty()) {
            return core::Status::error(
                core::StatusCode::InvalidFormat,
                "verified native SwiftUI route has no target framework or symbol");
        }

        const std::string requestedInstallName = installNameFor(route.targetFramework);
        auto frameworkRoute = router_.resolve(requestedInstallName);
        if (!frameworkRoute && publicFrameworkName(route.targetFramework)) {
            // Verified semantic contracts may introduce a new public Apple host
            // framework without requiring another hard-coded compatibility
            // table. The actual dlopen/dlsym path still goes through the shared
            // FrameworkRouter and fails closed if the framework is absent.
            router_.addRoute(requestedInstallName,
                             {requestedInstallName, true});
            frameworkRoute = router_.resolve(requestedInstallName);
        }
        if (!frameworkRoute || !frameworkRoute->forwardsToHost) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "verified SwiftUI route does not resolve through the shared host FrameworkRouter");
        }

        const std::string& targetInstallName = frameworkRoute->targetInstallName;
        auto library = openedLibraries.find(targetInstallName);
        if (library == openedLibraries.end()) {
            void* handle = dlopen(targetInstallName.c_str(), RTLD_LAZY | RTLD_LOCAL);
            if (handle == nullptr) {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "verified SwiftUI host framework is unavailable on this OS");
            }
            auto retained = std::shared_ptr<void>(handle, [](void* value) {
                if (value != nullptr) dlclose(value);
            });
            library = openedLibraries.emplace(targetInstallName, std::move(retained)).first;
        }

        const std::string lookupName = dlsymName(route.targetSymbol);
        void* address = dlsym(library->second.get(), lookupName.c_str());
        if (address == nullptr) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "verified SwiftUI host symbol is unavailable on this OS");
        }
        compatibilitySymbols_[contract.key.member] =
            reinterpret_cast<uint64_t>(address);
        ++configuration.registeredSymbols;
    }

    for (auto& [installName, library] : openedLibraries) {
        (void)installName;
        semanticRuntimeLibraries_.push_back(std::move(library));
    }
    if (out != nullptr) *out = configuration;
    return core::Status::ok();
}

std::optional<uint64_t> ApplicationRuntime::compatibilitySymbolAddressFor(
    std::string_view symbolName) const {
    const std::string key(symbolName);
    if (const auto hostCall = compatibilityHostCalls_.find(key);
        hostCall != compatibilityHostCalls_.end() && hostCall->second.nativeAddress != 0) {
        return hostCall->second.nativeAddress;
    }
    if (const auto data = compatibilityDataSymbols_.find(key);
        data != compatibilityDataSymbols_.end()) {
        return data->second.address;
    }
    const auto found = compatibilitySymbols_.find(key);
    return found == compatibilitySymbols_.end()
        ? std::nullopt : std::optional<uint64_t>(found->second);
}

}  // namespace mosaic::runtime
