#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::loader {

using ImageDigest = std::array<uint8_t, 32>;

class MappedImage;

enum class Architecture {
    Armv7,
    Armv7s,
    Arm64,
    Arm64e,
    X86_64,
};

constexpr bool is32BitArchitecture(Architecture architecture) {
    return architecture == Architecture::Armv7 || architecture == Architecture::Armv7s;
}

constexpr bool isArmArchitecture(Architecture architecture) {
    return architecture == Architecture::Armv7 || architecture == Architecture::Armv7s ||
           architecture == Architecture::Arm64 || architecture == Architecture::Arm64e;
}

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
    uint32_t reserved1 = 0;
    uint32_t reserved2 = 0;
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

struct DysymtabInfo {
    uint32_t localSymbolIndex = 0;
    uint32_t localSymbolCount = 0;
    uint32_t externalSymbolIndex = 0;
    uint32_t externalSymbolCount = 0;
    uint32_t undefinedSymbolIndex = 0;
    uint32_t undefinedSymbolCount = 0;
    uint32_t indirectSymbolOffset = 0;
    uint32_t indirectSymbolCount = 0;
};

struct ImageEncryptionInfo {
    uint64_t fileOffset = 0;
    uint64_t size = 0;
    uint32_t cryptId = 0;

    [[nodiscard]] bool encrypted() const noexcept { return cryptId != 0 && size != 0; }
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

struct FunctionStartInfo {
    // Canonical unslid guest VM address. ARM images use a separate Thumb flag
    // rather than leaking the historical low-bit ISA marker into the address.
    uint64_t address = 0;
    bool thumb = false;
};

struct ImageInfo {
    std::string installName;
    std::string path;
    uint64_t sliceOffset = 0;
    uint64_t sliceSize = 0;
    uint64_t slide = 0;
    Architecture architecture = Architecture::Arm64;
    uint32_t cpuType = 0;
    uint32_t cpuSubtype = 0;
    ImageType type = ImageType::Unknown;
    std::optional<uint64_t> entryPointOffset;
    std::optional<uint64_t> entryPointStackSize;
    std::optional<LinkeditDataInfo> codeSignature;
    std::optional<LinkeditDataInfo> chainedFixups;
    std::optional<LinkeditDataInfo> exportsTrie;
    std::optional<LinkeditDataInfo> functionStartsData;
    std::optional<DyldInfo> dyldInfo;
    std::optional<SymbolTableInfo> symbolTable;
    std::optional<DysymtabInfo> dysymtab;
    std::optional<ImageEncryptionInfo> encryption;
    // True for images extracted from a dyld shared cache: no embedded
    // LC_DYLD_INFO/LC_DYLD_CHAINED_FIXUPS payload remains, imports are described
    // by LC_DYSYMTAB indirect symbols, and data pointers may still use compact
    // cache slide-info encodings that require the original cache tables.
    bool sharedCacheExtracted = false;
    // True when the materializable segments are not packed contiguously in
    // virtual address space (for example shared-cache segment layouts).
    bool nonContiguousSegments = false;
    std::vector<std::string> dependencies;
    std::vector<std::string> importedSymbols;
    std::vector<size_t> weakDependencyIndexes;
    std::vector<size_t> reexportedDependencyIndexes;
    std::vector<size_t> upwardDependencyIndexes;
    std::vector<std::string> runPaths;
    std::vector<SegmentInfo> segments;
    std::vector<ExportedSymbol> exports;
    std::vector<FunctionStartInfo> functionStarts;
    // SHA-256 of the exact file bytes whose CodeDirectory was accepted.
    // Materialization uses this to bind verification to the mapped image.
    std::optional<ImageDigest> verifiedSourceDigest;

    [[nodiscard]] bool isEncrypted() const noexcept {
        return encryption.has_value() && encryption->encrypted();
    }
};

class ProtectedImageMaterializer {
public:
    virtual ~ProtectedImageMaterializer() = default;

    /// Materialize one encrypted, slice-relative file range into guest memory.
    /// The source bytes remain the original protected bytes from disk.
    virtual core::Status materializeEncryptedRange(
        std::string_view path, const ImageInfo& image, uint64_t fileOffset,
        std::span<const uint8_t> protectedBytes,
        std::span<uint8_t> destination) const = 0;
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
    core::Status materializeImage(
        const std::string& path, uint64_t loadAddress, MappedImage& out,
        const ProtectedImageMaterializer* protectedMaterializer = nullptr,
        const ImageDigest* expectedSourceDigest = nullptr) const;
    core::Status loadImage(const std::string& path);
    const std::vector<ImageInfo>& images() const { return images_; }

private:
    std::vector<ImageInfo> images_;
};

Architecture hostArchitecture();

}  // namespace mosaic::loader
