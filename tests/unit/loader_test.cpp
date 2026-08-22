#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string>
#include <vector>

#include <unistd.h>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachOLoader.h>
#include <mosaic/loader/MappedImage.h>

#include "TestSupport.h"

namespace {

class TemporaryFile {
public:
    explicit TemporaryFile(std::span<const uint8_t> contents) {
        static unsigned int ordinal = 0;
        path_ = std::filesystem::temp_directory_path() /
                ("mosaic-loader-test-" + std::to_string(getpid()) + "-" +
                 std::to_string(ordinal++) + ".bin");
        std::ofstream output(path_, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(contents.data()),
                     static_cast<std::streamsize>(contents.size()));
    }

    explicit TemporaryFile(std::string_view contents)
        : TemporaryFile(std::span(reinterpret_cast<const uint8_t*>(contents.data()),
                                  contents.size())) {}

    ~TemporaryFile() {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }

    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

std::vector<uint8_t> readFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    require(static_cast<bool>(input), "test can read its own executable");
    const auto size = input.tellg();
    require(size >= 0, "test executable size is available");
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    input.seekg(0);
    require(bytes.empty() || static_cast<bool>(input.read(reinterpret_cast<char*>(bytes.data()), size)),
            "test can read its complete executable");
    return bytes;
}

void appendBig32(std::vector<uint8_t>& bytes, uint32_t value) {
    bytes.push_back(static_cast<uint8_t>(value >> 24U));
    bytes.push_back(static_cast<uint8_t>(value >> 16U));
    bytes.push_back(static_cast<uint8_t>(value >> 8U));
    bytes.push_back(static_cast<uint8_t>(value));
}

}  // namespace

int main(int argc, char** argv) try {
    require(argc > 0, "test executable path is available");

    mosaic::loader::MachOLoader loader;
    mosaic::loader::ImageInfo image;
    auto status = loader.inspectImage(argv[0], image);
    require(static_cast<bool>(status), status.message);
    require(image.type == mosaic::loader::ImageType::Executable,
            "test executable is recognized as MH_EXECUTE");
    require(!image.segments.empty(), "test executable exposes at least one segment");
    require(image.entryPointOffset.has_value(), "test executable exposes LC_MAIN");
    require(image.sliceSize > 0, "selected Mach-O slice has a size");

    status = loader.loadImage(argv[0]);
    require(static_cast<bool>(status), status.message);
    require(loader.images().size() == 1, "loadImage records a validated image");

    mosaic::loader::MappedImage mapped;
    status = loader.materializeImage(argv[0], 0, mapped);
    require(static_cast<bool>(status), status.message);
    require(!mapped.bytes().empty(), "materialized image owns guest memory");
    require(mapped.loadAddress() == mapped.preferredBaseAddress(),
            "default materialization preserves preferred addresses");
    require(mapped.slide() == 0, "default materialization has no slide");
    require(mapped.entryPointAddress().has_value(),
            "materialized executable resolves its runtime entry point");
    const auto text = std::find_if(image.segments.begin(), image.segments.end(),
                                   [](const auto& segment) { return segment.name == "__TEXT"; });
    require(text != image.segments.end(), "test executable contains __TEXT");
    const auto textOffset = mapped.offsetForVMAddress(text->virtualAddress, text->fileSize);
    require(textOffset.has_value(), "__TEXT preferred address maps to guest memory");
    require(mapped.bytes()[*textOffset] == 0xcf && mapped.bytes()[*textOffset + 1] == 0xfa,
            "materialized __TEXT starts with the Mach-O magic");

    mosaic::loader::MappedImage slid;
    constexpr uint64_t kTestSlide = 0x4000;
    status = loader.materializeImage(argv[0], mapped.preferredBaseAddress() + kTestSlide, slid);
    require(static_cast<bool>(status), status.message);
    require(slid.slide() == kTestSlide, "explicit load address applies a deterministic slide");
    require(*slid.entryPointAddress() == *mapped.entryPointAddress() + kTestSlide,
            "runtime entry point follows the image slide");

    const auto executable = readFile(argv[0]);
    require(image.sliceOffset + image.sliceSize <= executable.size(),
            "selected test executable slice is within its file");
    std::vector<uint8_t> universal;
    appendBig32(universal, 0xcafebabe);  // FAT_MAGIC
    appendBig32(universal, 1);           // nfat_arch
    appendBig32(universal, 0x0100000c);  // CPU_TYPE_ARM64
    appendBig32(universal, image.architecture == mosaic::loader::Architecture::Arm64e ? 2 : 0);
    appendBig32(universal, 28);  // slice offset after fat_header + fat_arch
    appendBig32(universal, static_cast<uint32_t>(image.sliceSize));
    appendBig32(universal, 0);  // alignment
    universal.insert(universal.end(), executable.begin() + image.sliceOffset,
                     executable.begin() + image.sliceOffset + image.sliceSize);
    TemporaryFile universalFile(universal);
    mosaic::loader::ImageInfo universalImage;
    status = loader.inspectImage(universalFile.path().string(), universalImage);
    require(static_cast<bool>(status), status.message);
    require(universalImage.sliceOffset == 28, "FAT loader selects the ARM64 slice");
    require(universalImage.type == mosaic::loader::ImageType::Executable,
            "selected FAT slice is parsed as an executable");

    mosaic::loader::ImageInfo missing;
    status = loader.inspectImage("/definitely/missing/Mosaic.app/Mosaic", missing);
    require(status.code == mosaic::core::StatusCode::NotFound,
            "missing image reports NotFound");

    TemporaryFile truncated("MZ");
    mosaic::loader::ImageInfo malformed;
    status = loader.inspectImage(truncated.path().string(), malformed);
    require(status.code == mosaic::core::StatusCode::InvalidFormat,
            "truncated image reports InvalidFormat");

    std::cout << "Mach-O loader tests passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "Mach-O loader test failed: " << error.what() << '\n';
    return 1;
}
