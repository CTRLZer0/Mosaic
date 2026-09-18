/*
 * Mosaic — Legacy32 guest image resolver.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <string>

#include <Dyld32DependencyGraph.h>
#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

struct Legacy32GuestImageLocatorConfig {
    std::string sourceBundlePath;
    std::string guestBundlePath;
    // Optional host directory representing the guest filesystem root.
    // Only /System, /usr and /Library are resolved through this root.
    std::string guestSystemRoot;
};

core::Status makeLegacy32GuestImageLocator(
    const Legacy32GuestImageLocatorConfig& config,
    Dyld32ImageLocator& locator);

}  // namespace mosaic::legacy32
