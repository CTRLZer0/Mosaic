#pragma once

#include <string>

#include <mosaic/core/Status.h>

namespace mosaic::process {

struct ApplicationInfo {
    std::string bundlePath;
    std::string infoPlistPath;
    std::string bundleIdentifier;
    std::string displayName;
    std::string version;
    std::string executableName;
    std::string executablePath;
};

class ApplicationBundle {
public:
    core::Status inspect(const std::string& bundlePath, ApplicationInfo& out) const;
};

}  // namespace mosaic::process
