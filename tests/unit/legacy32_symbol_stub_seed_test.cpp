/*
 * Mosaic — ARM32 symbol-stub AOT seed contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AOT32SeedDiscovery.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace mosaic::legacy32;

namespace {

void put32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset + 0U] = static_cast<uint8_t>(value);
    bytes[offset + 1U] = static_cast<uint8_t>(value >> 8U);
    bytes[offset + 2U] = static_cast<uint8_t>(value >> 16U);
    bytes[offset + 3U] = static_cast<uint8_t>(value >> 24U);
}

void writeFixture(const std::filesystem::path& path, uint32_t stride) {
    constexpr size_t kHeader = 28U;
    constexpr size_t kSegment = 56U;
    constexpr size_t kSection = 68U;
    std::vector<uint8_t> bytes(kHeader + kSegment + kSection, 0U);
    put32(bytes, 0U, 0xfeedfaceU);       // MH_MAGIC
    put32(bytes, 4U, 12U);               // CPU_TYPE_ARM
    put32(bytes, 8U, 9U);                // ARM_V7
    put32(bytes, 12U, 2U);               // MH_EXECUTE
    put32(bytes, 16U, 1U);               // ncmds
    put32(bytes, 20U, kSegment + kSection);
    put32(bytes, kHeader + 0U, 1U);       // LC_SEGMENT
    put32(bytes, kHeader + 4U, kSegment + kSection);
    put32(bytes, kHeader + 24U, 0x1000U); // vmaddr
    put32(bytes, kHeader + 28U, 0x1000U); // vmsize
    put32(bytes, kHeader + 40U, 5U);      // maxprot RX
    put32(bytes, kHeader + 44U, 5U);      // initprot RX
    put32(bytes, kHeader + 48U, 1U);      // nsects
    const size_t section = kHeader + kSegment;
    put32(bytes, section + 32U, 0x1000U); // addr
    put32(bytes, section + 36U, 0x20U);   // two 16-byte stubs
    put32(bytes, section + 56U, 0x80000408U); // instructions | S_SYMBOL_STUBS
    put32(bytes, section + 64U, stride);  // reserved2 = stub size
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    assert(out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}

}  // namespace

int main() {
    const auto path = std::filesystem::temp_directory_path() /
        "mosaic-legacy32-symbol-stub-seed.bin";
    writeFixture(path, 16U);

    mosaic::loader::ImageInfo image;
    image.architecture = mosaic::loader::Architecture::Armv7;
    image.sliceOffset = 0U;
    image.sliceSize = 28U + 56U + 68U;
    mosaic::loader::SegmentInfo text;
    text.name = "__TEXT";
    text.virtualAddress = 0x1000U;
    text.virtualSize = 0x1000U;
    text.initialProtection = 5;
    image.segments.push_back(text);

    std::vector<AOT32BlockKey> seeds;
    assert(AOT32SeedDiscovery::appendSymbolStubs(path.string(), image, 0x2000, seeds));
    assert(seeds.size() == 2U);
    assert(seeds[0].guestPC == 0x3000U && seeds[0].mode == AOT32BlockMode::Arm);
    assert(seeds[1].guestPC == 0x3010U && seeds[1].mode == AOT32BlockMode::Arm);

    writeFixture(path, 0U);
    seeds.clear();
    assert(!AOT32SeedDiscovery::appendSymbolStubs(path.string(), image, seeds));
    assert(seeds.empty());
    std::error_code error;
    std::filesystem::remove(path, error);
    return 0;
}
