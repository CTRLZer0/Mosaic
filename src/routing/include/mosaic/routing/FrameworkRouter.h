/*
 * Mosaic — framework routing table.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: low-overhead guest install-name routing.
 * Changelog:
 * - 2026-08-28: preserve optional-like caller API with a zero-copy route view.
 * - 2026-08-28: replace ordered lookup with heterogeneous hash routing.
 */
#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace mosaic::routing {

struct Route {
    std::string targetInstallName;
    bool forwardsToHost = false;
};

/// Nullable non-owning view returned by FrameworkRouter::resolve().
///
/// It intentionally mirrors the small part of std::optional<Route> used by
/// existing callers (`has_value`, bool conversion, `operator->`, `operator*`)
/// while avoiding a Route/string copy on every successful lookup.
class ResolvedRoute {
public:
    ResolvedRoute() noexcept = default;
    explicit ResolvedRoute(const Route* route) noexcept : route_(route) {}

    bool has_value() const noexcept { return route_ != nullptr; }
    explicit operator bool() const noexcept { return has_value(); }
    const Route* operator->() const noexcept { return route_; }
    const Route& operator*() const noexcept { return *route_; }

private:
    const Route* route_ = nullptr;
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
    void addRoute(const std::string& installName, Route route);

    /// Returns only a route explicitly registered by policy or caller.
    /// Unlike resolve(), this never falls back to generic Apple host forwarding.
    ResolvedRoute resolveExplicit(std::string_view installName) const;

    /// Returns a stable view into the routing table. The view remains valid
    /// until a later addRoute() potentially rehashes the table.
    ResolvedRoute resolve(std::string_view installName) const;

private:
    std::unordered_map<std::string, Route, TransparentStringHash, std::equal_to<>> routes_;
};

}  // namespace mosaic::routing
