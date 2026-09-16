/*
 * Mosaic — ARM32 dyld image-set preparation contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <Dyld32ImageSetLoader.h>

#include <algorithm>
#include <array>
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

uint32_t readWord(const GuestAddressSpace& memory, uint32_t address) {
    std::array<uint8_t, 4> bytes{};
    assert(memory.read(address, std::span<uint8_t>(bytes)));
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8U) |
           (static_cast<uint32_t>(bytes[2]) << 16U) |
           (static_cast<uint32_t>(bytes[3]) << 24U);
}

size_t align4(size_t value) {
    return (value + 3U) & ~size_t{3U};
}

std::vector<uint8_t> segmentCommand(std::string_view name,
                                    uint32_t vmAddress,
                                    uint32_t vmSize,
                                    uint32_t fileOffset,
                                    uint32_t fileSize,
                                    uint32_t initialProtection) {
    std::vector<uint8_t> command(kSegmentCommandSize, 0U);
    putLE32(command, 0U, kSegment);
    putLE32(command, 4U, kSegmentCommandSize);
    for (size_t index = 0; index < name.size() && index < 16U; ++index) {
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
    putLE32(command, 8U, 1U);  // ARM_THREAD_STATE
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
    for (size_t index = 0; index < value.size(); ++index) {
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

std::vector<uint8_t> makeImage(
    uint32_t fileType,
    const std::vector<std::vector<uint8_t>>& commands,
    size_t fileSize) {
    size_t commandsSize = 0U;
    for (const auto& command : commands) commandsSize += command.size();
    assert(28U + commandsSize < 0x200U);

    std::vector<uint8_t> bytes(fileSize, 0U);
    putLE32(bytes, 0U, 0xfeedfaceU);
    putLE32(bytes, 4U, 12U); // CPU_TYPE_ARM
    putLE32(bytes, 8U, 9U);  // ARMv7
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
    // Bind _foo from dylib ordinal 1 into __DATA+0x100.
    const std::vector<uint8_t> bind = {
        0x11U,                         // SET_DYLIB_ORDINAL_IMM(1)
        0x40U, '_', 'f', 'o', 'o', 0U, // SET_SYMBOL
        0x51U,                         // SET_TYPE POINTER
        0x71U, 0x80U, 0x02U,          // SET_SEGMENT(1), offset 0x100
        0x90U,                         // DO_BIND
        0x00U,                         // DONE
    };

    std::vector<std::vector<uint8_t>> commands;
    commands.push_back(segmentCommand("__TEXT", 0x1000U, 0x1000U,
                                      0U, 0x1000U, 0x05U));
    commands.push_back(segmentCommand("__DATA", 0x2000U, 0x1000U,
                                      0x1000U, 0x1000U, 0x03U));
    commands.push_back(threadCommand(0x1200U, 0x20U)); // CPSR.T
    commands.push_back(stringCommand(kRPath, 12U,
                                     "@executable_path/Frameworks"));
    commands.push_back(stringCommand(kLoadDylib, 24U,
                                     "@rpath/A.framework/A"));
    commands.push_back(dyldInfoCommand(0U, 0U, 0x1800U,
                                       static_cast<uint32_t>(bind.size())));

    auto bytes = makeImage(2U, commands, 0x2000U);
    std::copy(bind.begin(), bind.end(), bytes.begin() + 0x1800U);
    // A tiny Thumb block at the entry; execution is not needed by this test.
    bytes[0x200U] = 0xfeU;
    bytes[0x201U] = 0xe7U;
    return bytes;
}

std::vector<uint8_t> makeDylib() {
    // Rebase __DATA+0x100. The stored pointer is a Thumb function pointer to
    // preferred 0x1200 and therefore carries bit 0.
    const std::vector<uint8_t> rebase = {
        0x11U,             // SET_TYPE POINTER
        0x21U, 0x80U, 0x02U, // SET_SEGMENT(1), offset 0x100
        0x51U,             // DO_REBASE_IMM_TIMES(1)
        0x00U,             // DONE
    };

    // root --"_foo"--> regular export at encoded image offset 0x201.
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
        ("mosaic-dyld32-imageset-" +
         std::to_string(static_cast<long long>(::getpid())));
    std::filesystem::create_directories(root);
    const auto mainFile = root / "Legacy";
    const auto dylibFile = root / "A";
    const auto pluginFile = root / "Plugin";
    writeFile(mainFile, makeMain());
    writeFile(dylibFile, makeDylib());
    writeFile(pluginFile, makeDylib());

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

    GuestAddressSpace memory;
    Dyld32ImageSetConfig config;
    config.graph.maximumImages = 8U;
    config.graph.maximumDependenciesPerImage = 8U;
    config.graph.maximumLoadDepth = 8U;
    config.dylibRegionStart = 0x40000000U;
    config.dylibRegionEndExclusive = 0x50000000U;
    config.imageAlignment = 0x10000U;
    config.imageGuardGap = 0x10000U;
    config.additionalRoots.push_back({pluginFile.string(),
                                      "/Applications/Legacy.app/PlugIns/Plugin.bundle/Plugin"});

    Dyld32LoadedImageSet loaded;
    assert(Dyld32ImageSetLoader::load(
        mainFile.string(), "/Applications/Legacy.app/Legacy",
        locator, memory, config, loaded));

    assert(loaded.graph.nodes.size() == 3U);
    assert(loaded.images.size() == 3U);
    assert(loaded.layouts.size() == 3U);
    assert(loaded.binds.size() == 3U);
    assert(loaded.entryAddress == 0x1200U);
    assert(loaded.initialThreadState.has_value());
    assert(loaded.initialThreadState->pc == 0x1200U);
    assert(loaded.initialThreadState->thumb());

    // The dependency preferred base is 0x1000 and it is deterministically slid
    // to the configured 0x40000000 dylib region.
    assert(loaded.images[1].preferredBaseAddress == 0x1000U);
    assert(loaded.images[1].runtimeBaseAddress == 0x40000000U);
    assert(loaded.layouts[1].slide == 0x3ffff000LL);

    // An explicitly supplied MH_DYLIB root joins the same image generation and
    // receives the next deterministic slot without disturbing the process root.
    assert(loaded.images[2].runtimeBaseAddress == 0x40020000U);
    assert(loaded.layouts[2].slide == 0x4001f000LL);

    // Main regular bind resolves dylib::_foo. The export encodes Thumb in bit 0.
    assert(loaded.binds[0].regular.bindOperations == 1U);
    assert(loaded.binds[0].regular.symbolsResolved == 1U);
    assert(readWord(memory, 0x2100U) == 0x40000201U);

    // The dependency's own pointer rebase received the exact same non-zero slide.
    assert(readWord(memory, 0x40001100U) == 0x40000201U);

    // Final protections were installed only after all rebasing/binding finished.
    assert(memory.validate(0x1000U, 4U, MemoryAccess::Read | MemoryAccess::Execute));
    assert(!memory.validate(0x1000U, 4U, MemoryAccess::Write));
    assert(memory.validate(0x2000U, 4U, MemoryAccess::Read | MemoryAccess::Write));
    assert(memory.validate(0x40000000U, 4U,
                           MemoryAccess::Read | MemoryAccess::Execute));
    assert(!memory.validate(0x40000000U, 4U, MemoryAccess::Write));
    assert(memory.validate(0x40001000U, 4U,
                           MemoryAccess::Read | MemoryAccess::Write));
    assert(memory.validate(0x40020000U, 4U,
                           MemoryAccess::Read | MemoryAccess::Execute));

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return 0;
}
