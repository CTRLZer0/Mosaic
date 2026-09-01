/*
 * Mosaic — end-to-end multi-image AOT32 compiler contract.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32Compiler.h>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <unistd.h>

using namespace mosaic::legacy32;

namespace {

constexpr uint32_t kSegment = 0x01U;
constexpr uint32_t kUnixThread = 0x05U;
constexpr uint32_t kLoadDylib = 0x0cU;
constexpr uint32_t kIdDylib = 0x0dU;
constexpr uint32_t kRPath = 0x8000001cU;
constexpr uint32_t kDyldInfoOnly = 0x80000022U;
constexpr uint32_t kDyldExportsTrie = 0x80000033U;
constexpr uint32_t kSegmentCommandSize = 56U;
constexpr uint32_t kThreadCommandSize = 16U + 17U * sizeof(uint32_t);
constexpr uint32_t kDyldInfoCommandSize = 48U;

void putLE32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset + 0U] = static_cast<uint8_t>(value);
    bytes[offset + 1U] = static_cast<uint8_t>(value >> 8U);
    bytes[offset + 2U] = static_cast<uint8_t>(value >> 16U);
    bytes[offset + 3U] = static_cast<uint8_t>(value >> 24U);
}

size_t align4(size_t value) { return (value + 3U) & ~size_t{3U}; }

std::vector<uint8_t> segmentCommand(std::string_view name,
                                    uint32_t vmAddress,
                                    uint32_t vmSize,
                                    uint32_t fileOffset,
                                    uint32_t fileSize,
                                    uint32_t initialProtection) {
    std::vector<uint8_t> command(kSegmentCommandSize, 0U);
    putLE32(command, 0U, kSegment);
    putLE32(command, 4U, kSegmentCommandSize);
    for (size_t index = 0U; index < name.size() && index < 16U; ++index) {
        command[8U + index] = static_cast<uint8_t>(name[index]);
    }
    putLE32(command, 24U, vmAddress);
    putLE32(command, 28U, vmSize);
    putLE32(command, 32U, fileOffset);
    putLE32(command, 36U, fileSize);
    putLE32(command, 40U, 7U);
    putLE32(command, 44U, initialProtection);
    return command;
}

std::vector<uint8_t> threadCommand(uint32_t pc, uint32_t cpsr) {
    std::vector<uint8_t> command(kThreadCommandSize, 0U);
    putLE32(command, 0U, kUnixThread);
    putLE32(command, 4U, kThreadCommandSize);
    putLE32(command, 8U, 1U);
    putLE32(command, 12U, 17U);
    putLE32(command, 16U + 13U * 4U, 0x2efffff0U);
    putLE32(command, 16U + 15U * 4U, pc);
    putLE32(command, 16U + 16U * 4U, cpsr);
    return command;
}

std::vector<uint8_t> stringCommand(uint32_t commandType,
                                   uint32_t fixedSize,
                                   std::string_view value) {
    const size_t size = align4(static_cast<size_t>(fixedSize) + value.size() + 1U);
    std::vector<uint8_t> command(size, 0U);
    putLE32(command, 0U, commandType);
    putLE32(command, 4U, static_cast<uint32_t>(size));
    putLE32(command, 8U, fixedSize);
    for (size_t index = 0U; index < value.size(); ++index) {
        command[fixedSize + index] = static_cast<uint8_t>(value[index]);
    }
    return command;
}

std::vector<uint8_t> dyldInfoCommand(uint32_t rebaseOffset,
                                     uint32_t rebaseSize,
                                     uint32_t bindOffset,
                                     uint32_t bindSize) {
    std::vector<uint8_t> command(kDyldInfoCommandSize, 0U);
    putLE32(command, 0U, kDyldInfoOnly);
    putLE32(command, 4U, kDyldInfoCommandSize);
    putLE32(command, 8U, rebaseOffset);
    putLE32(command, 12U, rebaseSize);
    putLE32(command, 16U, bindOffset);
    putLE32(command, 20U, bindSize);
    return command;
}

std::vector<uint8_t> linkeditCommand(uint32_t commandType,
                                     uint32_t offset,
                                     uint32_t size) {
    std::vector<uint8_t> command(16U, 0U);
    putLE32(command, 0U, commandType);
    putLE32(command, 4U, 16U);
    putLE32(command, 8U, offset);
    putLE32(command, 12U, size);
    return command;
}

std::vector<uint8_t> makeImage(uint32_t fileType,
                               const std::vector<std::vector<uint8_t>>& commands,
                               size_t fileSize) {
    size_t commandsSize = 0U;
    for (const auto& command : commands) commandsSize += command.size();
    assert(28U + commandsSize < 0x200U);
    std::vector<uint8_t> bytes(fileSize, 0U);
    putLE32(bytes, 0U, 0xfeedfaceU);
    putLE32(bytes, 4U, 12U);
    putLE32(bytes, 8U, 9U);
    putLE32(bytes, 12U, fileType);
    putLE32(bytes, 16U, static_cast<uint32_t>(commands.size()));
    putLE32(bytes, 20U, static_cast<uint32_t>(commandsSize));
    size_t cursor = 28U;
    for (const auto& command : commands) {
        std::copy(command.begin(), command.end(), bytes.begin() + cursor);
        cursor += command.size();
    }
    return bytes;
}

std::vector<uint8_t> makeMain() {
    const std::vector<uint8_t> bind = {
        0x11U,
        0x40U, '_', 'f', 'o', 'o', 0U,
        0x51U,
        0x71U, 0x80U, 0x02U,
        0x90U,
        0x00U,
    };
    std::vector<std::vector<uint8_t>> commands;
    commands.push_back(segmentCommand("__TEXT", 0x1000U, 0x1000U,
                                      0U, 0x1000U, 0x05U));
    commands.push_back(segmentCommand("__DATA", 0x2000U, 0x1000U,
                                      0x1000U, 0x1000U, 0x03U));
    commands.push_back(threadCommand(0x1201U, 0U)); // historical Thumb bit
    commands.push_back(stringCommand(kRPath, 12U,
                                     "@executable_path/Frameworks"));
    commands.push_back(stringCommand(kLoadDylib, 24U,
                                     "@rpath/A.framework/A"));
    commands.push_back(dyldInfoCommand(0U, 0U, 0x1800U,
                                       static_cast<uint32_t>(bind.size())));
    auto bytes = makeImage(2U, commands, 0x2000U);
    std::copy(bind.begin(), bind.end(), bytes.begin() + 0x1800U);
    bytes[0x200U] = 0xfeU;
    bytes[0x201U] = 0xe7U; // Thumb B .
    return bytes;
}

std::vector<uint8_t> makeDylib() {
    const std::vector<uint8_t> rebase = {
        0x11U,
        0x21U, 0x80U, 0x02U,
        0x51U,
        0x00U,
    };
    const std::vector<uint8_t> exports = {
        0x00U, 0x01U,
        '_', 'f', 'o', 'o', 0x00U, 0x08U,
        0x03U, 0x00U, 0x81U, 0x04U, 0x00U,
    };
    std::vector<std::vector<uint8_t>> commands;
    commands.push_back(segmentCommand("__TEXT", 0x1000U, 0x1000U,
                                      0U, 0x1000U, 0x05U));
    commands.push_back(segmentCommand("__DATA", 0x2000U, 0x1000U,
                                      0x1000U, 0x1000U, 0x03U));
    commands.push_back(stringCommand(kIdDylib, 24U, "@rpath/A.framework/A"));
    commands.push_back(dyldInfoCommand(0x1800U,
                                       static_cast<uint32_t>(rebase.size()),
                                       0U, 0U));
    commands.push_back(linkeditCommand(kDyldExportsTrie, 0x1820U,
                                       static_cast<uint32_t>(exports.size())));
    auto bytes = makeImage(6U, commands, 0x2000U);
    putLE32(bytes, 0x1100U, 0x1201U);
    std::copy(rebase.begin(), rebase.end(), bytes.begin() + 0x1800U);
    std::copy(exports.begin(), exports.end(), bytes.begin() + 0x1820U);
    bytes[0x200U] = 0xfeU;
    bytes[0x201U] = 0xe7U;
    return bytes;
}

void writeFile(const std::filesystem::path& path,
               const std::vector<uint8_t>& bytes) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    assert(stream.good());
}

}  // namespace

int main() {
    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-aot32-multi-" +
         std::to_string(static_cast<long long>(::getpid())));
    std::filesystem::create_directories(root);
    const auto mainFile = root / "Legacy";
    const auto dylibFile = root / "A";
    const auto artifactFile = root / "Legacy.mo32";
    writeFile(mainFile, makeMain());
    writeFile(dylibFile, makeDylib());

    const std::unordered_map<std::string, std::string> files = {
        {"/Applications/Legacy.app/Frameworks/A.framework/A", dylibFile.string()},
    };
    const Dyld32ImageLocator locator = [&](std::string_view guestPath,
                                            std::string& sourcePath) {
        const auto found = files.find(std::string(guestPath));
        if (found == files.end()) {
            return mosaic::core::Status::error(
                mosaic::core::StatusCode::NotFound, "guest image not staged");
        }
        sourcePath = found->second;
        return mosaic::core::Status::ok();
    };

    Dyld32ImageSetConfig imageSet;
    imageSet.graph.maximumImages = 8U;
    imageSet.graph.maximumDependenciesPerImage = 8U;
    imageSet.graph.maximumLoadDepth = 8U;
    imageSet.dylibRegionStart = 0x40000000U;
    imageSet.dylibRegionEndExclusive = 0x50000000U;
    imageSet.imageAlignment = 0x10000U;
    imageSet.imageGuardGap = 0x10000U;

    AOT32CompileConfig config;
    config.graph.maximumBlocks = 16U;
    config.graph.maximumInstructionsPerBlock = 8U;
    config.graph.maximumBytesPerBlock = 32U;

    AOT32Artifact artifact;
    AOT32CompileReport report;
    assert(AOT32Compiler::compileImageSet(
        mainFile.string(), "/Applications/Legacy.app/Legacy",
        locator, imageSet, config, artifact, &report));
    assert(report.loadedImageCount == 2U);
    assert(report.guestEntryPoint == 0x1200U);
    assert(report.entryMode == AOT32BlockMode::Thumb);
    assert(report.dyldBindOperationCount == 1U);
    assert(report.exportSeedCount == 1U);
    assert(report.compiledBlockCount == 2U);
    assert(AOT32Image::findBlock(artifact, 0x1200U,
                                 AOT32BlockMode::Thumb) != nullptr);
    assert(AOT32Image::findBlock(artifact, 0x40000200U,
                                 AOT32BlockMode::Thumb) != nullptr);

    report = {};
    assert(AOT32Compiler::compileImageSetToFile(
        mainFile.string(), "/Applications/Legacy.app/Legacy", locator,
        imageSet, artifactFile.string(), config, &report));
    assert(report.loadedImageCount == 2U);
    AOT32Artifact persisted;
    assert(AOT32Image::read(artifactFile.string(), persisted));
    assert(AOT32Image::validate(persisted));
    assert(persisted.blocks.size() == 2U);
    assert(AOT32Image::findBlock(persisted, 0x40000200U,
                                 AOT32BlockMode::Thumb) != nullptr);

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return 0;
}
