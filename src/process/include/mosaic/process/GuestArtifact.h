/*
 * Mosaic — guest artifact classification.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: cheap host-neutral classification before runtime-specific preflight.
 */
#pragma once

#include <string>

#include <mosaic/core/Status.h>

namespace mosaic::process {

enum class GuestArtifactKind {
    Unknown,
    AppleApplicationBundle,
    AndroidPackage,
};

struct GuestArtifactInfo {
    GuestArtifactKind kind = GuestArtifactKind::Unknown;
    std::string containerPath;
    std::string launchPath;
};

core::Status inspectGuestArtifact(const std::string& path, GuestArtifactInfo& out);

}  // namespace mosaic::process
