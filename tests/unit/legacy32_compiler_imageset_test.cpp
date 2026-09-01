/*
 * Mosaic — multi-image AOT32 compiler contracts.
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
constexpr uint32_t kExportsTrie = 0x80000033U;
constexpr uint32_t kSegmentCommandSize = 56U;
constexpr uint32_t kThreadCommandSize = 16U + 17U * 4U;

void put32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset + 0U] = static_cast<uint8_t>(value);
    bytes[offset + 1U] = static_cast<uint8_t>(value >> 8U);
    bytes[offset + 2U] = static_cast<uint8_t>(value >> 16U);
    bytes[offset + 3U] = static_cast<uint8_t>(value >> 24U);
}

size_t align4(size_t value) { return (value + 3U) & ~size_t{3U}; }

std::vector<uint8_t> segment() {
    std::vector<uint8_t> command(kSegmentCommandSize, 0U);
    put32(command, 0U, kSegment);
    put32(command, 4U, kSegmentCommandSize);
    constexpr char name[] = "__TEXT";
    for (size_t i = 0; i + 1U < sizeof(name); ++i) command[8U + i] = name[i];
    put32(command, 24U, 0x1000U);
    put32(command, 28U, 0x1000U);
    put32(command, 32U, 0U);
    put32(command, 36U, 0x1000U);
    put32(command, 40U, 7U);
    put32(command, 44U, 5U);
    return command;
}

std::vector<uint8_t> thread() {
    std::vector<uint8_t> command(kThreadCommandSize, 0U);
    put32(command, 0U, kUnixThread);
    put32(command, 4U, kThreadCommandSize);
    put32(command, 8U, 1U);
    put32(command, 12U, 17U);
    put32(command, 16U + 13U * 4U, 0x2efffff0U);
    put32(command, 16U + 15U * 4U, 0x1200U);
    put32(command, 16U + 16U * 4U, 1U << 5U); // CPSR.T
    return command;
}

std::vector<uint8_t> stringCommand(uint32_t type, uint32_t fixed,
                                   std::string_view value) {
    const size_t size = align4(fixed + value.size() + 1U);
    std::vector<uint8_t> command(size, 0U);
    put32(command, 0U, type);
    put32(command, 4U, static_cast<uint32_t>(size));
    put32(command, 8U, fixed);
    std::copy(value.begin(), value.end(), command.begin() + fixed);
    return command;
}

std::vector<uint8_t> linkedit(uint32_t type, uint32_t offset, uint32_t size) {
    std::vector<uint8_t> command(16U, 0U);
    put32(command, 0U, type);
    put32(command, 4U, 16U);
    put32(command, 8U, offset);
    put32(command, 12U, size);
    return command;
}

std::vector<uint8_t> image(uint32_t fileType,
                           const std::vector<std::vector<uint8_t>>& commands) {
    size_t commandsSize = 0U;
    for (const auto& command : commands) commandsSize += command.size();
    assert(28U + commandsSize < 0x200U);
    std::vector<uint8_t> bytes(0x1000U, 0U);
    put32(bytes, 0U, 0xfeedfaceU);
    put32(bytes, 4U, 12U);
    put32(bytes, 8U, 9U);
    put32(bytes, 12U, fileType);
    put32(bytes, 16U, static_cast<uint32_t>(commands.size()));
    put32(bytes, 20U, static_cast<uint32_t>(commandsSize));
    size_t cursor = 28U;
    for (const auto& command : commands) {
        std::copy(command.begin(), command.end(), bytes.begin() + cursor);
        cursor += command.size();
    }
    // Thumb B . at preferred 0x1200 (file offset 0x200).
    bytes[0x200U] = 0xfeU;
    bytes[0x201U] = 0xe7U;
    return bytes;
}

std::vector<uint8_t> makeMain() {
    return image(2U, {
        segment(), thread(),
        stringCommand(kRPath, 12U, "@executable_path/Frameworks"),
        stringCommand(kLoadDylib, 24U, "@rpath/A.framework/A"),
    });
}

std::vector<uint8_t> makeDylib() {
    // root --"_foo"--> regular Thumb export at image offset 0x201.
    const std::vector<uint8_t> trie = {
        0x00U, 0x01U,
        '_', 'f', 'o', 'o', 0x00U, 0x08U,
        0x03U, 0x00U, 0x81U, 0x04U, 0x00U,
    };
    auto bytes = image(6U, {
        segment(),
        stringCommand(kIdDylib, 24U, "@rpath/A.framework/A"),
        linkedit(kExportsTrie, 0x300U, static_cast<uint32_t>(trie.size())),
    });
    std::copy(trie.begin(), trie.end(), bytes.begin() + 0x300U);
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
        ("mosaic-aot32-imageset-" +
         std::to_string(static_cast<long long>(::getpid())));
    std::filesystem::create_directories(root);
    const auto mainFile = root / "Legacy";
    const auto dylibFile = root / "A";
    writeFile(mainFile, makeMain());
    writeFile(dylibFile, makeDylib());

    const std::unordered_map<std::string, std::string> staged = {
        {"/Applications/Legacy.app/Frameworks/A.framework/A", dylibFile.string()},
    };
    const Dyld32ImageLocator locator = [&](std::string_view guest,
                                            std::string& source) {
        const auto found = staged.find(std::string(guest));
        if (found == staged.end()) {
            return mosaic::core::Status::error(
                mosaic::core::StatusCode::NotFound, "not staged");
        }
        source = found->second;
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
        mainFile.string(), "/Applications/Legacy.app/Legacy", locator,
        imageSet, config, artifact, &report));
    assert(report.loadedImageCount == 2U);
    assert(report.guestEntryPoint == 0x1200U);
    assert(report.entryMode == AOT32BlockMode::Thumb);
    assert(report.exportSeedCount == 1U);
    assert(report.compiledBlockCount == 2U);
    assert(AOT32Image::findBlock(artifact, 0x1200U,
                                 AOT32BlockMode::Thumb) != nullptr);
    assert(AOT32Image::findBlock(artifact, 0x40000200U,
                                 AOT32BlockMode::Thumb) != nullptr);

    bool sawDylibExport = false;
    for (const auto& record : report.seedProvenance) {
        if (record.key.guestPC == 0x40000200U &&
            record.key.mode == AOT32BlockMode::Thumb &&
            record.source == AOT32SeedSource::Export &&
            record.imageIndex == 1U) {
            sawDylibExport = true;
        }
    }
    assert(sawDylibExport);

    // Same input/config must produce a byte-identical in-memory artifact.
    AOT32Artifact second;
    AOT32CompileReport secondReport;
    assert(AOT32Compiler::compileImageSet(
        mainFile.string(), "/Applications/Legacy.app/Legacy", locator,
        imageSet, config, second, &secondReport));
    assert(second.blocks.size() == artifact.blocks.size());
    assert(second.thunks.size() == artifact.thunks.size());
    assert(second.code == artifact.code);
    assert(second.header.blockCount == artifact.header.blockCount);
    assert(second.header.codeSize == artifact.header.codeSize);

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return 0;
}
