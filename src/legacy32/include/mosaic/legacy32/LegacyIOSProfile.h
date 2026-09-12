/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: coherent guest-visible iOS version and framework capability profile.
 */
#pragma once

#include <cstdint>
#include <string_view>

namespace mosaic::legacy32 {

struct IOSVersion {
    uint16_t major = 10;
    uint16_t minor = 3;
    uint16_t patch = 4;
};

enum class LegacyDeviceFamily : uint8_t {
    IPhone,
    IPad,
};

class LegacyIOSProfile {
public:
    static LegacyIOSProfile last32BitIOS(LegacyDeviceFamily family);

    const IOSVersion& version() const { return version_; }
    LegacyDeviceFamily deviceFamily() const { return family_; }

    bool isVersionAtLeast(uint16_t major, uint16_t minor = 0, uint16_t patch = 0) const;
    bool frameworkAvailable(std::string_view framework) const;

    bool supportsScenes() const { return false; }
    bool supportsOpenGLES2() const { return true; }
    bool supportsOpenGLES3() const { return true; }
    bool supportsBackgroundTasksFramework() const { return false; }

private:
    IOSVersion version_{};
    LegacyDeviceFamily family_ = LegacyDeviceFamily::IPhone;
};

}  // namespace mosaic::legacy32
