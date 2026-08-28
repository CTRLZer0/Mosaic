/*
 * Mosaic — framework routing table.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: low-overhead guest install-name routing.
 * Changelog:
 * - 2026-08-28: return stable route references instead of copying route strings.
 * - 2026-08-28: replace ordered lookup with heterogeneous hash routing.
 */
#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace mosaic::routing {

struct Route {
    std::string targetInstallName;
    bool forwardsToHost = false;
};

struct TransparentStringHash {
    using is_transparent = void;

    size_t operator()(std::string_view value) const noexcept {
        return std::hash<std::string_view>{}(value);
    }

    size_t operator()(const std::string& value) const noexcept {
        return (*this)(std::string_view(value));
    }
};

class FrameworkRouter {
public:
    using ResolvedRoute = std::reference_wrapper<const Route>;

    void addRoute(const std::string& installName, Route route);

    /// Returns a stable reference into the routing table. Callers that only
    /// inspect a route therefore do not copy/allocate `targetInstallName` on
    /// every dependency lookup. References remain valid until the router is
    /// mutated by `addRoute()` and potentially rehashed.
    std::optional<ResolvedRoute> resolve(std::string_view installName) const;

private:
    std::unordered_map<std::string, Route, TransparentStringHash, std::equal_to<>> routes_;
};

}  // namespace mosaic::routing
