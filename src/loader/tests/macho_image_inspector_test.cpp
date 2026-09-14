/*
 * Mosaic — architecture-aware Mach-O inspection contract tests.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

#include <mosaic/loader/MachOImageInspector.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void writeLittle32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1U] = static_cast<uint8_t>(value >> 8U);
    bytes[offset + 2U] = static_cast<uint8_t>(value >> 16U);
    bytes[offset + 3U] = static_cast<uint8_t>(value >> 24U);
}

void writeBig32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset] = static_cast<uint8_t>(value >> 24U);
    bytes[offset + 1U] = static_cast<uint8_t>(value >> 16U);
    bytes[offset + 2U] = static_cast<uint8_t>(value >> 8U);
    bytes[offset + 3U] = static_cast<uint8_t>(value);
}

std::filesystem::path writeFixture(const std::vector<uint8_t>& bytes, const char* suffix) {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto path = std::filesystem::temp_directory_path() /
                      ("mosaic-image-inspector-" + std::to_string(nonce) + suffix);
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    require(static_cast<bool>(stream), "Mach-O inspector fixture writes to disk");
    return path;
}

struct Cleanup {
    std::vector<std::filesystem::path> paths;
    ~Cleanup() {
        std::error_code ignored;
        for (const auto& path : paths)
            std::filesystem::remove(path, ignored);
    }
};

} // namespace

int main() {
    using namespace mosaic::loader;

    Cleanup cleanup;
    MachOImageInspector inspector;
    ImageInfo image;

    constexpr size_t kArm32HeaderSize = 28U;
    constexpr size_t kMainCommandSize = 24U;
    constexpr size_t kSymtabCommandSize = 24U;
    constexpr size_t kNList32Size = 12U;
    const std::string importedName = "_imported";
    const size_t symbolOffset = kArm32HeaderSize + kMainCommandSize + kSymtabCommandSize;
    const size_t stringOffset = symbolOffset + kNList32Size;
    const size_t stringSize = importedName.size() + 2U;

    std::vector<uint8_t> arm32(stringOffset + stringSize, 0U);
    writeLittle32(arm32, 0U, 0xfeedfaceU);
    writeLittle32(arm32, 4U, 12U);
    writeLittle32(arm32, 8U, 9U);
    writeLittle32(arm32, 12U, 2U);
    writeLittle32(arm32, 16U, 2U);
    writeLittle32(arm32, 20U, kMainCommandSize + kSymtabCommandSize);

    writeLittle32(arm32, kArm32HeaderSize, 0x80000028U);
    writeLittle32(arm32, kArm32HeaderSize + 4U, kMainCommandSize);
    writeLittle32(arm32, kArm32HeaderSize + 8U, 4U);
    writeLittle32(arm32, kArm32HeaderSize + 16U, 0x1234U);

    const size_t symtab = kArm32HeaderSize + kMainCommandSize;
    writeLittle32(arm32, symtab, 0x2U);
    writeLittle32(arm32, symtab + 4U, kSymtabCommandSize);
    writeLittle32(arm32, symtab + 8U, static_cast<uint32_t>(symbolOffset));
    writeLittle32(arm32, symtab + 12U, 1U);
    writeLittle32(arm32, symtab + 16U, static_cast<uint32_t>(stringOffset));
    writeLittle32(arm32, symtab + 20U, static_cast<uint32_t>(stringSize));

    writeLittle32(arm32, symbolOffset, 1U);
    arm32[symbolOffset + 4U] = 0x01U;
    std::copy(importedName.begin(), importedName.end(), arm32.begin() + stringOffset + 1U);
    const auto arm32Path = writeFixture(arm32, "-armv7");
    cleanup.paths.push_back(arm32Path);

    auto status = inspector.inspectImage(arm32Path.string(), image);
    require(static_cast<bool>(status), "thin ARMv7 image is inspected");
    require(image.architecture == Architecture::Armv7,
            "thin ARMv7 image selects the ARM32 inspector");
    require(image.type == ImageType::Executable, "thin ARMv7 image preserves executable type");

    require(image.cpuType == 12U && image.cpuSubtype == 9U,
            "thin ARMv7 image preserves CPU identity metadata");
    require(image.entryPointStackSize.has_value() && *image.entryPointStackSize == 0x1234U,
            "thin ARMv7 image preserves LC_MAIN stack size");
    require(image.importedSymbols.size() == 1U && image.importedSymbols.front() == importedName,
            "thin ARMv7 image decodes undefined external symbols from LC_SYMTAB");

    std::vector<uint8_t> arm64(32U, 0U);
    writeLittle32(arm64, 0U, 0xfeedfacfU);
    writeLittle32(arm64, 4U, 0x0100000cU);
    writeLittle32(arm64, 12U, 2U);
    const auto arm64Path = writeFixture(arm64, "-arm64");
    cleanup.paths.push_back(arm64Path);

    status = inspector.inspectImage(arm64Path.string(), image);
    require(static_cast<bool>(status), "thin ARM64 image is inspected");
    require(image.architecture == Architecture::Arm64,
            "thin ARM64 image selects the modern inspector");

    std::vector<uint8_t> fatArm32(28U + arm32.size(), 0U);
    writeBig32(fatArm32, 0U, 0xcafebabeU);
    writeBig32(fatArm32, 4U, 1U);
    writeBig32(fatArm32, 8U, 12U);
    writeBig32(fatArm32, 12U, 9U);
    writeBig32(fatArm32, 16U, 28U);
    writeBig32(fatArm32, 20U, static_cast<uint32_t>(arm32.size()));
    writeBig32(fatArm32, 24U, 2U);
    std::copy(arm32.begin(), arm32.end(), fatArm32.begin() + 28U);
    const auto fatArm32Path = writeFixture(fatArm32, "-fat-armv7");
    cleanup.paths.push_back(fatArm32Path);

    status = inspector.inspectImage(fatArm32Path.string(), image);
    require(static_cast<bool>(status), "FAT image with ARMv7 slice is inspected");
    require(image.architecture == Architecture::Armv7,
            "FAT image falls back to ARM32 only when no modern slice exists");

    std::vector<uint8_t> malformed64 = arm64;
    writeLittle32(malformed64, 16U, 1U);
    writeLittle32(malformed64, 20U, 8U);
    const auto malformedPath = writeFixture(malformed64, "-malformed-arm64");
    cleanup.paths.push_back(malformedPath);

    status = inspector.inspectImage(malformedPath.string(), image);
    require(!status, "malformed ARM64 image is rejected");
    require(status.code == mosaic::core::StatusCode::InvalidFormat,
            "malformed ARM64 image is not hidden by ARM32 fallback");

    auto armv6 = arm32;
    writeLittle32(armv6, 8U, 6U);
    const auto armv6Path = writeFixture(armv6, "-armv6");
    cleanup.paths.push_back(armv6Path);
    status = inspector.inspectImage(armv6Path.string(), image);
    require(!status && status.code == mosaic::core::StatusCode::Unsupported,
            "unsupported 32-bit ARM subtype is not misclassified as ARMv7");

    std::vector<uint8_t> encrypted(kArm32HeaderSize + 20U, 0U);
    writeLittle32(encrypted, 0U, 0xfeedfaceU);
    writeLittle32(encrypted, 4U, 12U);
    writeLittle32(encrypted, 8U, 9U);
    writeLittle32(encrypted, 12U, 2U);
    writeLittle32(encrypted, 16U, 1U);
    writeLittle32(encrypted, 20U, 20U);
    writeLittle32(encrypted, kArm32HeaderSize, 0x21U);
    writeLittle32(encrypted, kArm32HeaderSize + 4U, 20U);
    writeLittle32(encrypted, kArm32HeaderSize + 8U, 0U);
    writeLittle32(encrypted, kArm32HeaderSize + 12U, 4U);
    writeLittle32(encrypted, kArm32HeaderSize + 16U, 1U);
    const auto encryptedPath = writeFixture(encrypted, "-encrypted-armv7");
    cleanup.paths.push_back(encryptedPath);

    status = inspector.inspectImage(encryptedPath.string(), image);
    require(static_cast<bool>(status), "encrypted ARMv7 image is inspected statically");
    require(image.encryption.has_value() && image.encryption->fileOffset == 0U &&
                image.encryption->size == 4U && image.encryption->cryptId == 1U &&
                image.isEncrypted(),
            "ARMv7 inspection preserves LC_ENCRYPTION_INFO metadata");

    std::vector<uint8_t> chained(kArm32HeaderSize + 16U + 1U, 0U);
    writeLittle32(chained, 0U, 0xfeedfaceU);
    writeLittle32(chained, 4U, 12U);
    writeLittle32(chained, 8U, 9U);
    writeLittle32(chained, 12U, 2U);
    writeLittle32(chained, 16U, 1U);
    writeLittle32(chained, 20U, 16U);
    writeLittle32(chained, kArm32HeaderSize, 0x80000034U);
    writeLittle32(chained, kArm32HeaderSize + 4U, 16U);
    writeLittle32(chained, kArm32HeaderSize + 8U, static_cast<uint32_t>(kArm32HeaderSize + 16U));
    writeLittle32(chained, kArm32HeaderSize + 12U, 1U);
    const auto chainedPath = writeFixture(chained, "-chained-armv7");
    cleanup.paths.push_back(chainedPath);

    status = inspector.inspectImage(chainedPath.string(), image);
    require(static_cast<bool>(status), "ARMv7 image with chained fixups is inspected statically");
    require(image.chainedFixups.has_value() && image.chainedFixups->size == 1U,
            "ARMv7 inspection preserves LC_DYLD_CHAINED_FIXUPS metadata");

    std::vector<uint8_t> bindStream{0x3eU, 0x40U};
    const char strippedName[] = "_stripped_import";
    bindStream.insert(bindStream.end(), strippedName, strippedName + sizeof(strippedName));
    bindStream.insert(bindStream.end(), {0x51U, 0x70U, 0x00U, 0x90U, 0x00U});

    constexpr size_t kSegmentCommandSize = 56U;
    constexpr size_t kDyldInfoCommandSize = 48U;
    const size_t strippedCommandsSize = kSegmentCommandSize + kDyldInfoCommandSize;
    const size_t strippedBindOffset = kArm32HeaderSize + strippedCommandsSize;
    std::vector<uint8_t> stripped(strippedBindOffset + bindStream.size(), 0U);
    writeLittle32(stripped, 0U, 0xfeedfaceU);
    writeLittle32(stripped, 4U, 12U);
    writeLittle32(stripped, 8U, 9U);
    writeLittle32(stripped, 12U, 2U);
    writeLittle32(stripped, 16U, 2U);
    writeLittle32(stripped, 20U, static_cast<uint32_t>(strippedCommandsSize));
    writeLittle32(stripped, kArm32HeaderSize, 0x1U);
    writeLittle32(stripped, kArm32HeaderSize + 4U, static_cast<uint32_t>(kSegmentCommandSize));
    writeLittle32(stripped, kArm32HeaderSize + 24U, 0x1000U);
    writeLittle32(stripped, kArm32HeaderSize + 28U, 0x1000U);
    writeLittle32(stripped, kArm32HeaderSize + 32U, 0U);
    writeLittle32(stripped, kArm32HeaderSize + 36U, static_cast<uint32_t>(stripped.size()));
    const size_t dyldOffset = kArm32HeaderSize + kSegmentCommandSize;
    writeLittle32(stripped, dyldOffset, 0x80000022U);
    writeLittle32(stripped, dyldOffset + 4U, static_cast<uint32_t>(kDyldInfoCommandSize));
    writeLittle32(stripped, dyldOffset + 16U, static_cast<uint32_t>(strippedBindOffset));
    writeLittle32(stripped, dyldOffset + 20U, static_cast<uint32_t>(bindStream.size()));
    std::copy(bindStream.begin(), bindStream.end(), stripped.begin() + strippedBindOffset);
    const auto strippedPath = writeFixture(stripped, "-stripped-armv7");
    cleanup.paths.push_back(strippedPath);

    status = inspector.inspectImage(strippedPath.string(), image);
    require(static_cast<bool>(status), "stripped ARMv7 image is inspected");
    require(std::find(image.importedSymbols.begin(), image.importedSymbols.end(),
                      "_stripped_import") != image.importedSymbols.end(),
            "ARMv7 inspector enriches imported symbols from classic bind streams");

    std::cout << "architecture-aware Mach-O inspection contracts passed\n";
    return 0;
}
