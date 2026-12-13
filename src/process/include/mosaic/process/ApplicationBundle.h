/*
 * Mosaic — Apple application bundle inspection.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: normalized metadata and executable resolution for Apple .app bundles.
 * Changelog:
 * - 2026-08-31: expose minimum system version through shared bundle metadata.
 * - 2026-08-31: expose root-layout iOS/iPadOS bundles beside macOS Contents bundles.
 */
#pragma once

#include <string>

#include <mosaic/core/Status.h>

namespace mosaic::process {

enum class ApplicationBundleLayout {
    MacOSContents,
    AppleMobileRoot,
};

struct ApplicationInfo {
    std::string bundlePath;
    std::string infoPlistPath;
    std::string bundleIdentifier;
    std::string displayName;
    std::string version;
    std::string executableName;
    std::string executablePath;
    std::string minimumSystemVersion;
    std::string mainStoryboardName;
    /// CFBundleIconFile as written in Info.plist (extension optional).
    std::string iconFile;
    ApplicationBundleLayout layout = ApplicationBundleLayout::MacOSContents;

    [[nodiscard]] bool isNativeMobileApplication() const {
        return layout == ApplicationBundleLayout::AppleMobileRoot;
    }
};

class ApplicationBundle {
public:
    core::Status inspect(const std::string& bundlePath, ApplicationInfo& out) const;
};

}  // namespace mosaic::process
