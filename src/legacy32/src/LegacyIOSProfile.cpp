/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/LegacyIOSProfile.h>

#include <array>

namespace mosaic::legacy32 {

LegacyIOSProfile LegacyIOSProfile::last32BitIOS(LegacyDeviceFamily family) {
    LegacyIOSProfile profile;
    profile.version_ = {10, 3, 4};
    profile.family_ = family;
    return profile;
}

bool LegacyIOSProfile::isVersionAtLeast(uint16_t major, uint16_t minor, uint16_t patch) const {
    if (version_.major != major) return version_.major > major;
    if (version_.minor != minor) return version_.minor > minor;
    return version_.patch >= patch;
}

bool LegacyIOSProfile::frameworkAvailable(std::string_view framework) const {
    // Framework availability is intentionally described at a coarse level.
    // Individual symbols are resolved dynamically against the host and then
    // constrained by the guest-visible version profile.
    static constexpr std::array<std::string_view, 13> frameworks = {
        "Foundation",
        "CoreFoundation",
        "UIKit",
        "CoreGraphics",
        "QuartzCore",
        "OpenGLES",
        "AudioToolbox",
        "AVFoundation",
        "CoreAudio",
        "CoreMedia",
        "CoreVideo",
        "GameController",
        "Security",
    };
    for (const auto candidate : frameworks) {
        if (candidate == framework) return true;
    }
    return false;
}

}  // namespace mosaic::legacy32
