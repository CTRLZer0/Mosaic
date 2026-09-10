/*
 * Mosaic — runtime framework route resolver.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <optional>
#include <string_view>

#include <mosaic/compatibility/ShimRegistry.h>
#include <mosaic/routing/FrameworkRouter.h>

namespace mosaic::runtime {

/// Resolves explicit runtime overrides first, then the authoritative
/// compatibility registry, and finally generic host forwarding.
std::optional<routing::Route> resolveFrameworkRoute(
    const routing::FrameworkRouter& overrides,
    const compatibility::ShimRegistry& registry,
    std::string_view installName);

}  // namespace mosaic::runtime
