/*
 * Mosaic — runtime framework route resolver.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/runtime/FrameworkRouteResolver.h>

namespace mosaic::runtime {

std::optional<routing::Route> resolveFrameworkRoute(
    const routing::FrameworkRouter& overrides,
    const compatibility::ShimRegistry& registry,
    std::string_view installName) {
    if (const auto explicitRoute = overrides.resolveExplicit(installName)) {
        return *explicitRoute;
    }

    if (const auto* descriptor = registry.resolveInstallName(installName)) {
        if (descriptor->implementation !=
            compatibility::ShimImplementation::NativeForwarded) {
            if (descriptor->runtimeInstallName.empty()) return std::nullopt;
            return routing::Route{descriptor->runtimeInstallName, false};
        }
    }

    if (const auto hostRoute = overrides.resolve(installName)) return *hostRoute;
    return std::nullopt;
}

}  // namespace mosaic::runtime
