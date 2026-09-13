/*
 * Mosaic — framework routing table.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: allocation-minimal install-name canonicalization and lookup.
 * Changelog:
 * - 2026-08-30: let unknown Apple system install names reach the real host loader before declaring them unsupported.
 * - 2026-08-28: preserve optional-like caller semantics with zero-copy views.
 * - 2026-08-28: make the common lookup path allocation-free and O(1) average.
 */
#include <mosaic/routing/FrameworkRouter.h>

#include <map>
#include <mutex>
#include <optional>

namespace mosaic::routing {

namespace {

constexpr size_t kMaximumDynamicHostRoutes = 4096;


#if defined(__APPLE__)
std::optional<std::string> canonicalizedAppleSwiftRuntimeInstallName(
    std::string_view installName) {
    constexpr std::string_view kRPathPrefix = "@rpath/";
    constexpr std::string_view kSwiftPrefix = "libswift";
    constexpr std::string_view kDylibSuffix = ".dylib";
    if (!installName.starts_with(kRPathPrefix)) return std::nullopt;
    const auto basename = installName.substr(kRPathPrefix.size());
    if (!basename.starts_with(kSwiftPrefix) || !basename.ends_with(kDylibSuffix) ||
        basename.find('/') != std::string_view::npos) {
        return std::nullopt;
    }
    std::string canonical("/usr/lib/swift/");
    canonical.append(basename);
    return canonical;
}
#endif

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

bool isAppleSystemInstallName(std::string_view installName) {
    // Explicit router entries always win, so desktop-only APIs such as AppKit,
    // OpenGL and CoreServices still reach Mosaic's compatibility providers.
    // Unknown paths below are merely candidates: ApplicationRuntime performs a
    // real dlopen/dlsym later and fails closed when iOS does not provide them.
    constexpr std::string_view prefixes[]{
        "/System/Library/Frameworks/",
        "/System/Library/PrivateFrameworks/",
        "/usr/lib/",
    };
    for (const auto prefix : prefixes) {
        if (installName.starts_with(prefix) && installName.size() > prefix.size()) {
            return true;
        }
    }
    return false;
}

const Route* dynamicHostRoute(std::string_view installName) {
    // std::map keeps element addresses stable across later insertions, which is
    // required by ResolvedRoute's non-owning view. The table grows only on the
    // cold dependency-classification path and is capped against hostile Mach-O
    // dependency lists.
    static std::mutex mutex;
    static std::map<std::string, Route, std::less<>> routes;
    std::lock_guard lock(mutex);
    if (const auto found = routes.find(installName); found != routes.end()) {
        return &found->second;
    }
    if (routes.size() >= kMaximumDynamicHostRoutes) return nullptr;
    auto [position, inserted] = routes.emplace(
        std::string(installName), Route{std::string(installName), true});
    (void)inserted;
    return &position->second;
}

}  // namespace

void FrameworkRouter::addRoute(const std::string& installName, Route route) {
    if (auto canonical = canonicalizedVersionedInstallName(installName); canonical.has_value()) {
        routes_[std::move(*canonical)] = std::move(route);
        return;
    }
    routes_[installName] = std::move(route);
}

ResolvedRoute FrameworkRouter::resolveExplicit(std::string_view installName) const {
    if (const auto direct = routes_.find(installName); direct != routes_.end()) {
        return ResolvedRoute(&direct->second);
    }
    if (const auto canonical = canonicalizedVersionedInstallName(installName);
        canonical.has_value()) {
        if (const auto found = routes_.find(*canonical); found != routes_.end()) {
            return ResolvedRoute(&found->second);
        }
    }
    return {};
}

ResolvedRoute FrameworkRouter::resolve(std::string_view installName) const {
    if (const auto explicitRoute = resolveExplicit(installName)) return explicitRoute;

#if defined(__APPLE__)
    // Swift frameworks built for iOS frequently encode the Swift runtime as
    // @rpath/libswift*.dylib while carrying /usr/lib/swift in LC_RPATH. A
    // manual Mach-O loader does not get dyld's implicit Swift-runtime rpath
    // expansion, so canonicalize these provider identities explicitly.
    if (const auto swiftRuntime = canonicalizedAppleSwiftRuntimeInstallName(installName);
        swiftRuntime.has_value()) {
        return ResolvedRoute(dynamicHostRoute(*swiftRuntime));
    }
#endif

    // Canonicalize versioned framework paths before generic host probing so
    // macOS '/Versions/A/' names reach the equivalent platform install name.
    if (const auto canonical = canonicalizedVersionedInstallName(installName);
        canonical.has_value()) {
        if (isAppleSystemInstallName(*canonical)) {
            return ResolvedRoute(dynamicHostRoute(*canonical));
        }
        return {};
    }

    if (isAppleSystemInstallName(installName)) {
        return ResolvedRoute(dynamicHostRoute(installName));
    }
    return {};
}

}  // namespace mosaic::routing
