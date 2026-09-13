/*
 * Mosaic — guest artifact classification implementation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/GuestArtifact.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>

namespace mosaic::process {
namespace {

std::string lowerExtension(const std::filesystem::path& path) {
    std::string value = path.extension().string();
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

core::Status unsupported() {
    return core::Status::error(core::StatusCode::Unsupported,
                               "unsupported guest artifact type");
}

}  // namespace

core::Status inspectGuestArtifact(const std::string& pathValue, GuestArtifactInfo& out) {
    out = {};
    if (pathValue.empty()) return unsupported();

    namespace fs = std::filesystem;
    std::error_code error;
    fs::path input(pathValue);
    fs::path canonical = fs::weakly_canonical(input, error);
    if (error || canonical.empty()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "guest artifact path cannot be resolved");
    }

    if (fs::is_directory(canonical, error) && !error) {
        if (fs::is_regular_file(canonical / "base.apk", error) && !error) {
            out.kind = GuestArtifactKind::AndroidPackage;
            out.containerPath = canonical.string();
            out.launchPath = (canonical / "base.apk").string();
            return core::Status::ok();
        }
        error.clear();
        if (fs::is_regular_file(canonical / "Contents" / "Info.plist", error) ||
            (!error && fs::is_regular_file(canonical / "Info.plist", error))) {
            out.kind = GuestArtifactKind::AppleApplicationBundle;
            out.containerPath = canonical.string();
            out.launchPath = canonical.string();
            return core::Status::ok();
        }
        return unsupported();
    }

    error.clear();
    if (fs::is_regular_file(canonical, error) && !error &&
        lowerExtension(canonical) == ".apk") {
        out.kind = GuestArtifactKind::AndroidPackage;
        out.containerPath = canonical.parent_path().string();
        out.launchPath = canonical.string();
        return core::Status::ok();
    }
    return unsupported();
}

}  // namespace mosaic::process
