/*
 * Mosaic — framework routing table.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: allocation-minimal install-name canonicalization and lookup.
 * Changelog:
 * - 2026-08-28: return references from successful lookups to avoid Route copies.
 * - 2026-08-28: make the common lookup path allocation-free and O(1) average.
 */
#include <mosaic/routing/FrameworkRouter.h>

namespace mosaic::routing {

namespace {

std::optional<std::string> canonicalizedVersionedInstallName(std::string_view installName) {
    constexpr std::string_view kFrameworkSuffix = ".framework";
    constexpr std::string_view kVersionsComponent = "/Versions/";

    const auto framework = installName.find(kFrameworkSuffix);
    if (framework == std::string_view::npos) return std::nullopt;

    const auto versions = framework + kFrameworkSuffix.size();
    if (installName.substr(versions, kVersionsComponent.size()) != kVersionsComponent) {
        return std::nullopt;
    }

    const auto versionName = versions + kVersionsComponent.size();
    const auto binary = installName.find('/', versionName);
    if (binary == std::string_view::npos) return std::nullopt;

    std::string canonical;
    canonical.reserve(installName.size() - (binary - versions));
    canonical.append(installName.substr(0, versions));
    canonical.append(installName.substr(binary));
    return canonical;
}

}  // namespace

void FrameworkRouter::addRoute(const std::string& installName, Route route) {
    if (auto canonical = canonicalizedVersionedInstallName(installName); canonical.has_value()) {
        routes_[std::move(*canonical)] = std::move(route);
        return;
    }
    routes_[installName] = std::move(route);
}

std::optional<FrameworkRouter::ResolvedRoute> FrameworkRouter::resolve(
    std::string_view installName) const {
    // Most guest load commands are already canonical. Heterogeneous lookup
    // avoids constructing a temporary std::string in that hot path, and cref
    // avoids copying the Route's target install name on a successful lookup.
    if (const auto direct = routes_.find(installName); direct != routes_.end()) {
        return std::cref(direct->second);
    }

    // Versioned macOS framework paths are less common. Pay the allocation only
    // when the path actually contains a Versions component.
    const auto canonical = canonicalizedVersionedInstallName(installName);
    if (!canonical.has_value()) return std::nullopt;

    const auto found = routes_.find(*canonical);
    return found == routes_.end()
        ? std::nullopt
        : std::optional<ResolvedRoute>(std::cref(found->second));
}

}  // namespace mosaic::routing
