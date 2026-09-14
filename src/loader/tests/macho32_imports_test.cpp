/*
 * Mosaic — ARM32 classic dyld import discovery contract tests.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <vector>

#include <mosaic/loader/MachO32Imports.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void appendSymbol(std::vector<uint8_t>& bytes, const char* symbol, uint8_t flags = 0) {
    bytes.push_back(static_cast<uint8_t>(0x40U | flags));
    while (*symbol != '\0')
        bytes.push_back(static_cast<uint8_t>(*symbol++));
    bytes.push_back(0);
}

void appendULEB128(std::vector<uint8_t>& bytes, uint64_t value) {
    do {
        uint8_t byte = static_cast<uint8_t>(value & 0x7fU);
        value >>= 7U;
        if (value != 0U)
            byte |= 0x80U;
        bytes.push_back(byte);
    } while (value != 0U);
}

std::filesystem::path writeFixture(const std::vector<uint8_t>& bytes) {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto path = std::filesystem::temp_directory_path() /
                      ("mosaic-arm32-imports-" + std::to_string(nonce) + ".bin");
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    require(static_cast<bool>(stream), "ARM32 import fixture writes to disk");
    return path;
}

} // namespace

int main() {
    using namespace mosaic::loader;

    std::vector<uint8_t> regular{0x11U};
    appendSymbol(regular, "_regular");
    regular.insert(regular.end(), {0x51U, 0x70U, 0x00U, 0x90U, 0x00U});

    std::vector<uint8_t> weak;
    appendSymbol(weak, "_weak", 0x01U);
    weak.insert(weak.end(), {0x51U, 0x70U, 0x00U, 0x90U, 0x00U});

    std::vector<uint8_t> lazy{0x12U};
    appendSymbol(lazy, "_lazy");
    lazy.insert(lazy.end(), {0x51U, 0x70U, 0x00U, 0x90U, 0x00U});

    std::vector<uint8_t> bytes;
    bytes.insert(bytes.end(), regular.begin(), regular.end());
    const size_t weakOffset = bytes.size();
    bytes.insert(bytes.end(), weak.begin(), weak.end());
    const size_t lazyOffset = bytes.size();
    bytes.insert(bytes.end(), lazy.begin(), lazy.end());

    const auto path = writeFixture(bytes);
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    } cleanup{path};

    ImageInfo image;
    image.architecture = Architecture::Armv7;
    image.sliceSize = bytes.size();
    SegmentInfo data;
    data.name = "__DATA";
    data.virtualAddress = 0x1000U;
    data.virtualSize = 0x1000U;
    image.segments.push_back(data);
    image.dependencies = {"/usr/lib/libA.dylib", "/usr/lib/libB.dylib"};
    image.dyldInfo = DyldInfo{};
    image.dyldInfo->bind = {0, regular.size()};
    image.dyldInfo->weakBind = {weakOffset, weak.size()};
    image.dyldInfo->lazyBind = {lazyOffset, lazy.size()};

    std::vector<ImportedSymbol> imports;
    auto status = MachO32Imports::decode(path.string(), image, imports);
    require(static_cast<bool>(status), "ARM32 import discovery succeeds");
    require(imports.size() == 3, "regular, weak and lazy imports are discovered");
    require(imports[0].name == "_regular" && imports[0].libraryOrdinal == 1,
            "regular import preserves symbol and dylib ordinal");
    require(imports[1].name == "_weak" && imports[1].libraryOrdinal == -3 && imports[1].weakImport,
            "weak stream preserves weak lookup semantics");
    require(imports[2].name == "_lazy" && imports[2].libraryOrdinal == 2 && imports[2].lazyBind,
            "lazy import preserves symbol, ordinal and lazy-bind identity");

    image.architecture = Architecture::Arm64;
    const auto successfulImports = imports;
    status = MachO32Imports::decode(path.string(), image, imports);
    require(!status, "ARM32 import discovery rejects non-ARM32 images");
    require(imports.size() == successfulImports.size() &&
                imports.front().name == successfulImports.front().name,
            "failed ARM32 import discovery preserves caller output");

    std::vector<uint8_t> overflow{0x11U};
    appendSymbol(overflow, "_overflow");
    overflow.insert(overflow.end(), {0x51U, 0x70U, 0x00U, 0xa0U});
    appendULEB128(overflow, std::numeric_limits<uint64_t>::max());
    overflow.push_back(0x00U);
    const auto overflowPath = writeFixture(overflow);
    Cleanup overflowCleanup{overflowPath};

    ImageInfo overflowImage;
    overflowImage.architecture = Architecture::Armv7;
    overflowImage.sliceSize = overflow.size();
    overflowImage.dependencies = {"/usr/lib/libA.dylib"};
    overflowImage.segments.push_back(data);
    overflowImage.dyldInfo = DyldInfo{};
    overflowImage.dyldInfo->bind = {0U, overflow.size()};

    std::vector<ImportedSymbol> preserved{{.name = "_preserved"}};
    status = MachO32Imports::decode(overflowPath.string(), overflowImage, preserved);
    require(!status, "ARM32 dyld pointer-advance overflow is rejected");
    require(preserved.size() == 1U && preserved.front().name == "_preserved",
            "overflow failure does not leak partially decoded imports");

    ImageInfo chainedImage = overflowImage;
    chainedImage.chainedFixups = LinkeditDataInfo{0U, 1U};
    std::vector<ImportedSymbol> chainedPreserved{{.name = "_chained-preserved"}};
    status = MachO32Imports::decode(path.string(), chainedImage, chainedPreserved);
    require(!status && status.code == mosaic::core::StatusCode::Unsupported,
            "classic ARM32 import discovery rejects chained-fixup images explicitly");
    require(chainedPreserved.size() == 1U && chainedPreserved.front().name == "_chained-preserved",
            "chained-fixup rejection preserves caller output");

    std::cout << "ARM32 Mach-O import discovery contracts passed\n";
    return 0;
}
