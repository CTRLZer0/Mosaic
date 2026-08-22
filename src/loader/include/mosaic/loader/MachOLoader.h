#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::loader {

class MappedImage;

enum class Architecture {
    Arm64,
    Arm64e,
};

enum class ImageType {
    Executable,
    DynamicLibrary,
    Bundle,
    Unknown,
};

struct SectionInfo {
    std::string name;
    std::string segmentName;
    uint64_t virtualAddress = 0;
    uint64_t size = 0;
    uint32_t fileOffset = 0;
    uint32_t alignment = 0;
    uint32_t flags = 0;
};

struct SegmentInfo {
    std::string name;
    uint64_t virtualAddress = 0;
    uint64_t virtualSize = 0;
    uint64_t fileOffset = 0;
    uint64_t fileSize = 0;
    int32_t maximumProtection = 0;
    int32_t initialProtection = 0;
    std::vector<SectionInfo> sections;
};

struct LinkeditDataInfo {
    uint64_t fileOffset = 0;
    uint64_t size = 0;
};

struct ImageInfo {
    std::string installName;
    std::string path;
    uint64_t sliceOffset = 0;
    uint64_t sliceSize = 0;
    uint64_t slide = 0;
    Architecture architecture = Architecture::Arm64;
    ImageType type = ImageType::Unknown;
    std::optional<uint64_t> entryPointOffset;
    std::optional<LinkeditDataInfo> codeSignature;
    std::optional<LinkeditDataInfo> chainedFixups;
    std::vector<std::string> dependencies;
    std::vector<SegmentInfo> segments;
};

class MachOLoader {
public:
    core::Status inspectImage(const std::string& path, ImageInfo& out) const;
    core::Status materializeImage(const std::string& path, uint64_t loadAddress,
                                  MappedImage& out) const;
    core::Status loadImage(const std::string& path);
    const std::vector<ImageInfo>& images() const { return images_; }

private:
    std::vector<ImageInfo> images_;
};

Architecture hostArchitecture();

}  // namespace mosaic::loader
