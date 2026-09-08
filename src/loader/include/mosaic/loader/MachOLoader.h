#pragma once

#include <cstddef>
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
    X86_64,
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

struct DyldInfo {
    LinkeditDataInfo rebase;
    LinkeditDataInfo bind;
    LinkeditDataInfo weakBind;
    LinkeditDataInfo lazyBind;
    LinkeditDataInfo exports;
};

struct SymbolTableInfo {
    uint64_t symbolOffset = 0;
    uint32_t symbolCount = 0;
    uint64_t stringOffset = 0;
    uint64_t stringSize = 0;
};

struct ExportedSymbol {
    std::string name;
    std::string importName;
    uint64_t imageOffset = 0;
    uint64_t flags = 0;
    uint64_t resolverOffset = 0;
    uint64_t reexportOrdinal = 0;

    bool isReexport() const { return (flags & 0x08U) != 0; }
    bool isAbsolute() const { return (flags & 0x03U) == 0x02U; }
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
    std::optional<uint64_t> entryPointStackSize;
    std::optional<LinkeditDataInfo> codeSignature;
    std::optional<LinkeditDataInfo> chainedFixups;
    std::optional<LinkeditDataInfo> exportsTrie;
    std::optional<DyldInfo> dyldInfo;
    std::optional<SymbolTableInfo> symbolTable;
    std::vector<std::string> dependencies;
    std::vector<std::string> importedSymbols;
    std::vector<size_t> weakDependencyIndexes;
    std::vector<size_t> reexportedDependencyIndexes;
    std::vector<std::string> runPaths;
    std::vector<SegmentInfo> segments;
    std::vector<ExportedSymbol> exports;
};

struct ImageInspectionStats {
    uint64_t fileBytes = 0;
    uint64_t bytesRead = 0;
    uint64_t readOperations = 0;
};

class MachOLoader {
public:
    core::Status inspectImage(const std::string& path, ImageInfo& out) const;
    // Same complete metadata/export contract, with measured inspection I/O.
    core::Status inspectImage(const std::string& path, ImageInfo& out,
                              ImageInspectionStats& stats) const;
    core::Status materializeImage(const std::string& path, uint64_t loadAddress,
                                  MappedImage& out) const;
    core::Status loadImage(const std::string& path);
    const std::vector<ImageInfo>& images() const { return images_; }

private:
    std::vector<ImageInfo> images_;
};

Architecture hostArchitecture();

}  // namespace mosaic::loader
