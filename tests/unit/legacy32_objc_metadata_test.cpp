/*
 * Mosaic — Objective-C ARM32 metadata discovery contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32GraphBuilder.h>
#include <mosaic/legacy32/AOT32SeedDiscovery.h>
#include <mosaic/legacy32/ObjC32MetadataScanner.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <span>
#include <vector>

using namespace mosaic::legacy32;

namespace {

void put32(GuestAddressSpace& memory, uint32_t address, uint32_t value) {
    const std::array<uint8_t, 4> bytes = {
        static_cast<uint8_t>(value),
        static_cast<uint8_t>(value >> 8U),
        static_cast<uint8_t>(value >> 16U),
        static_cast<uint8_t>(value >> 24U),
    };
    assert(memory.write(address, std::span<const uint8_t>(bytes)));
}

void writeThumbLoop(GuestAddressSpace& memory, uint32_t address) {
    constexpr std::array<uint8_t, 2> loop = {0xFEU, 0xE7U}; // B .
    assert(memory.write(address, std::span<const uint8_t>(loop)));
}

void writeMethodList(GuestAddressSpace& memory,
                     uint32_t address,
                     uint32_t encodedIMP) {
    put32(memory, address + 0U, 12U); // absolute method_t entry size
    put32(memory, address + 4U, 1U);  // count
    put32(memory, address + 8U, 0x5600U);  // SEL/name pointer (not dereferenced)
    put32(memory, address + 12U, 0x5610U); // type encoding pointer (not dereferenced)
    put32(memory, address + 16U, encodedIMP);
}

bool hasBlock(const AOT32CompiledGraph& graph, uint32_t pc) {
    for (const auto& block : graph.blocks) {
        if (block.key.guestPC == pc && block.key.mode == AOT32BlockMode::Thumb) return true;
    }
    return false;
}

}  // namespace

int main() {
    GuestAddressSpace memory;
    const auto rwx = MemoryAccess::Read | MemoryAccess::Write | MemoryAccess::Execute;
    assert(memory.map(0x3000U, GuestAddressSpace::kPageSize, rwx));
    assert(memory.map(0x5000U, GuestAddressSpace::kPageSize,
                      MemoryAccess::Read | MemoryAccess::Write));

    writeThumbLoop(memory, 0x3000U);
    writeThumbLoop(memory, 0x3010U);
    writeThumbLoop(memory, 0x3020U);

    // __objc_classlist[0] -> class_t @ 0x5100
    put32(memory, 0x5000U, 0x5100U);
    // __objc_catlist[0] -> category_t @ 0x5200
    put32(memory, 0x5004U, 0x5200U);

    // class_t: isa -> metaclass, dataBits -> class_ro_t.
    put32(memory, 0x5100U + 0U, 0x5140U);
    put32(memory, 0x5100U + 16U, 0x5180U);
    // metaclass_t: self-isa terminates traversal; own class_ro_t.
    put32(memory, 0x5140U + 0U, 0x5140U);
    put32(memory, 0x5140U + 16U, 0x51A0U);

    // class_ro_t::baseMethods is offset 20 in the 32-bit ObjC2 layout.
    put32(memory, 0x5180U + 20U, 0x5300U);
    put32(memory, 0x51A0U + 20U, 0x5340U);

    // category_t: name, cls, instanceMethods, classMethods.
    put32(memory, 0x5200U + 0U, 0x5620U);
    put32(memory, 0x5200U + 4U, 0x5100U);
    put32(memory, 0x5200U + 8U, 0x5380U);
    put32(memory, 0x5200U + 12U, 0x53C0U);

    writeMethodList(memory, 0x5300U, 0x3001U); // class instance method
    writeMethodList(memory, 0x5340U, 0x3011U); // class method via metaclass
    writeMethodList(memory, 0x5380U, 0x3021U); // category instance method
    writeMethodList(memory, 0x53C0U, 0x3001U); // duplicate category class IMP

    assert(memory.protect(0x3000U, GuestAddressSpace::kPageSize,
                          MemoryAccess::Read | MemoryAccess::Execute));

    mosaic::loader::ImageInfo image;
    image.architecture = mosaic::loader::Architecture::Armv7;

    mosaic::loader::SegmentInfo text;
    text.name = "__TEXT";
    text.virtualAddress = 0x3000U;
    text.virtualSize = GuestAddressSpace::kPageSize;
    text.initialProtection = 5;
    image.segments.push_back(text);

    mosaic::loader::SegmentInfo data;
    data.name = "__DATA";
    data.virtualAddress = 0x5000U;
    data.virtualSize = GuestAddressSpace::kPageSize;
    data.initialProtection = 3;

    mosaic::loader::SectionInfo classList;
    classList.name = "__objc_classlist";
    classList.segmentName = "__DATA";
    classList.virtualAddress = 0x5000U;
    classList.size = 4U;
    data.sections.push_back(classList);

    mosaic::loader::SectionInfo categoryList;
    categoryList.name = "__objc_catlist";
    categoryList.segmentName = "__DATA";
    categoryList.virtualAddress = 0x5004U;
    categoryList.size = 4U;
    data.sections.push_back(categoryList);
    image.segments.push_back(data);

    std::vector<uint32_t> rawIMPs;
    ObjC32MetadataReport metadata;
    assert(ObjC32MetadataScanner::collectIMPs(memory, image, rawIMPs, &metadata));
    assert(rawIMPs.size() == 4U);
    assert(metadata.classListEntries == 1U);
    assert(metadata.categoryListEntries == 1U);
    assert(metadata.classObjectsVisited == 2U);
    assert(metadata.methodListsVisited == 4U);
    assert(metadata.methodsVisited == 4U);

    AOT32GraphBuildConfig config;
    config.maximumBlocks = 16U;
    config.maximumInstructionsPerBlock = 8U;
    config.maximumBytesPerBlock = 32U;
    assert(AOT32SeedDiscovery::appendObjectiveCIMPs(memory, image,
                                                    config.staticSeeds,
                                                    &metadata));
    assert(config.staticSeeds.size() == 4U);
    assert(config.staticSeeds[0].guestPC == 0x3000U);
    assert(config.staticSeeds[0].mode == AOT32BlockMode::Thumb);

    AOT32CompiledGraph graph;
    const auto registers = AOT32RegisterMap::mosaicDefault();
    assert(AOT32GraphBuilder::build(memory,
                                     {0x3000U, AOT32BlockMode::Thumb},
                                     config, registers, graph));
    assert(graph.blocks.size() == 3U); // duplicate 0x3000 IMP is canonicalized
    assert(hasBlock(graph, 0x3000U));
    assert(hasBlock(graph, 0x3010U));
    assert(hasBlock(graph, 0x3020U));

    // Relative method-list entries have a different representation. They are
    // rejected until a dedicated decoder proves their pointer semantics.
    put32(memory, 0x5300U, 0x8000000CU);
    rawIMPs.clear();
    assert(!ObjC32MetadataScanner::collectIMPs(memory, image, rawIMPs, nullptr));
    assert(rawIMPs.empty());

    return 0;
}
