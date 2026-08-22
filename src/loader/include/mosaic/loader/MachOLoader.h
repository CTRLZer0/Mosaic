#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::loader {

enum class Architecture {
    Arm64,
    Arm64e,
};

struct ImageInfo {
    std::string installName;
    std::string path;
    uint64_t slide = 0;
    Architecture architecture = Architecture::Arm64;
};

class MachOLoader {
public:
    core::Status loadImage(const std::string& path);
    const std::vector<ImageInfo>& images() const { return images_; }

private:
    std::vector<ImageInfo> images_;
};

Architecture hostArchitecture();

}  // namespace mosaic::loader
