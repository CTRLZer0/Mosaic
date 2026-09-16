/*
 * Mosaic — classic ARM32 dyld rebase contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <Dyld32Rebaser.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>
#include <unistd.h>

using namespace mosaic::legacy32;

namespace {

uint32_t readWord(const GuestAddressSpace& memory, uint32_t address) {
    std::array<uint8_t, 4> bytes{};
    assert(memory.read(address, std::span<uint8_t>(bytes)));
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8U) |
           (static_cast<uint32_t>(bytes[2]) << 16U) |
           (static_cast<uint32_t>(bytes[3]) << 24U);
}

void writeWord(GuestAddressSpace& memory, uint32_t address, uint32_t value) {
    const std::array<uint8_t, 4> bytes = {
        static_cast<uint8_t>(value),
        static_cast<uint8_t>(value >> 8U),
        static_cast<uint8_t>(value >> 16U),
        static_cast<uint8_t>(value >> 24U),
    };
    assert(memory.write(address, std::span<const uint8_t>(bytes)));
}

void writeFile(const std::filesystem::path& path, std::span<const uint8_t> bytes) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    assert(stream.good());
}

}  // namespace

int main() {
    constexpr int64_t slide = 0x10000;
    constexpr uint32_t dataPreferred = 0x1000U;
    constexpr uint32_t textPreferred = 0x2000U;
    constexpr uint32_t dataRuntime = dataPreferred + static_cast<uint32_t>(slide);
    constexpr uint32_t textRuntime = textPreferred + static_cast<uint32_t>(slide);

    // POINTER @ data+0, TEXT_ABSOLUTE32 @ text+4, TEXT_PCREL32 @ text+8.
    constexpr std::array<uint8_t, 13> opcodes = {
        0x11U,
        0x20U, 0x00U,
        0x51U,
        0x12U,
        0x21U, 0x04U,
        0x51U,
        0x13U,
        0x21U, 0x08U,
        0x51U,
        0x00U,
    };

    std::vector<uint8_t> fileBytes(64U, 0U);
    constexpr size_t opcodeOffset = 32U;
    for (size_t index = 0; index < opcodes.size(); ++index) {
        fileBytes[opcodeOffset + index] = opcodes[index];
    }

    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-dyld32-rebase-" +
         std::to_string(static_cast<long long>(::getpid())));
    std::filesystem::create_directories(root);
    const auto path = root / "LegacyImage";
    writeFile(path, fileBytes);

    mosaic::loader::ImageInfo image;
    image.architecture = mosaic::loader::Architecture::Armv7;
    image.sliceOffset = 0U;
    image.sliceSize = fileBytes.size();

    mosaic::loader::SegmentInfo data;
    data.name = "__DATA";
    data.virtualAddress = dataPreferred;
    data.virtualSize = GuestAddressSpace::kPageSize;
    data.initialProtection = 0x03; // R|W
    image.segments.push_back(data);

    mosaic::loader::SegmentInfo text;
    text.name = "__TEXT";
    text.virtualAddress = textPreferred;
    text.virtualSize = GuestAddressSpace::kPageSize;
    text.initialProtection = 0x05; // R|X
    image.segments.push_back(text);

    mosaic::loader::DyldInfo dyld;
    dyld.rebase.fileOffset = opcodeOffset;
    dyld.rebase.size = opcodes.size();
    image.dyldInfo = dyld;

    GuestAddressSpace memory;
    assert(memory.map(dataRuntime, GuestAddressSpace::kPageSize,
                      MemoryAccess::Read | MemoryAccess::Write));
    assert(memory.map(textRuntime, GuestAddressSpace::kPageSize,
                      MemoryAccess::Read | MemoryAccess::Write));

    writeWord(memory, dataRuntime + 0U, 0x2000U);
    writeWord(memory, textRuntime + 4U, 0x3000U);
    writeWord(memory, textRuntime + 8U, 0x00000020U);

    Dyld32RebaseReport report;
    assert(Dyld32Rebaser::apply(path.string(), image, memory, slide, &report));
    assert(report.opcodeBytes == opcodes.size());
    assert(report.rebaseOperations == 3U);

    assert(readWord(memory, dataRuntime + 0U) == 0x12000U);
    assert(readWord(memory, textRuntime + 4U) == 0x13000U);
    assert(readWord(memory, textRuntime + 8U) == 0x00000020U);

    // Slide zero remains a strict validation pass rather than a special case.
    GuestAddressSpace zeroSlideMemory;
    assert(zeroSlideMemory.map(dataPreferred, GuestAddressSpace::kPageSize,
                               MemoryAccess::Read | MemoryAccess::Write));
    assert(zeroSlideMemory.map(textPreferred, GuestAddressSpace::kPageSize,
                               MemoryAccess::Read | MemoryAccess::Write));
    writeWord(zeroSlideMemory, dataPreferred, 0x2000U);
    writeWord(zeroSlideMemory, textPreferred + 4U, 0x3000U);
    writeWord(zeroSlideMemory, textPreferred + 8U, 0x20U);
    assert(Dyld32Rebaser::apply(path.string(), image, zeroSlideMemory, 0, nullptr));
    assert(readWord(zeroSlideMemory, dataPreferred) == 0x2000U);
    assert(readWord(zeroSlideMemory, textPreferred + 4U) == 0x3000U);
    assert(readWord(zeroSlideMemory, textPreferred + 8U) == 0x20U);

    // Current Apple ld may use the LC_DYLD_INFO byte count itself as the end
    // marker and omit REBASE_OPCODE_DONE. Exact EOF after a complete opcode is
    // therefore valid, while the decoder remains strict about partial ULEBs.
    image.dyldInfo->rebase.size = opcodes.size() - 1U;
    GuestAddressSpace boundedStreamMemory;
    assert(boundedStreamMemory.map(dataPreferred, GuestAddressSpace::kPageSize,
                                   MemoryAccess::Read | MemoryAccess::Write));
    assert(boundedStreamMemory.map(textPreferred, GuestAddressSpace::kPageSize,
                                   MemoryAccess::Read | MemoryAccess::Write));
    writeWord(boundedStreamMemory, dataPreferred, 0x2000U);
    writeWord(boundedStreamMemory, textPreferred + 4U, 0x3000U);
    writeWord(boundedStreamMemory, textPreferred + 8U, 0x20U);
    Dyld32RebaseReport boundedReport;
    assert(Dyld32Rebaser::apply(path.string(), image, boundedStreamMemory, 0, &boundedReport));
    assert(boundedReport.opcodeBytes == opcodes.size() - 1U);
    assert(boundedReport.rebaseOperations == 3U);

    constexpr std::array<uint8_t, 3> truncatedULEB = {0x11U, 0x20U, 0x80U};
    const auto malformedPath = root / "TruncatedRebase";
    writeFile(malformedPath, truncatedULEB);
    image.sliceSize = truncatedULEB.size();
    image.dyldInfo->rebase.fileOffset = 0U;
    image.dyldInfo->rebase.size = truncatedULEB.size();
    GuestAddressSpace malformedMemory;
    assert(malformedMemory.map(dataPreferred, GuestAddressSpace::kPageSize,
                               MemoryAccess::Read | MemoryAccess::Write));
    const auto malformedStatus =
        Dyld32Rebaser::apply(malformedPath.string(), image, malformedMemory, 0, nullptr);
    assert(!malformedStatus);

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return 0;
}
