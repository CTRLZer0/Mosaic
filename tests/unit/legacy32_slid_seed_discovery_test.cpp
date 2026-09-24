/*
 * Mosaic — slid ARM32 AOT target-discovery contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AOT32SeedDiscovery.h>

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

void expectThumbTarget(const std::vector<AOT32BlockKey>& seeds,
                       uint32_t pc) {
    assert(seeds.size() == 1U);
    assert(seeds[0].guestPC == pc);
    assert(seeds[0].mode == AOT32BlockMode::Thumb);
}

}  // namespace

int main() {
    constexpr int64_t slide = 0x3ffff000LL;
    constexpr uint32_t runtimeText = 0x40000000U;
    constexpr uint32_t runtimeData = 0x40001000U;
    constexpr uint32_t runtimeTarget = 0x40000200U;
    constexpr uint32_t encodedRuntimeTarget = runtimeTarget | 1U;

    mosaic::loader::ImageInfo image;
    image.architecture = mosaic::loader::Architecture::Armv7;

    mosaic::loader::SegmentInfo text;
    text.name = "__TEXT";
    text.virtualAddress = 0x1000U;
    text.virtualSize = GuestAddressSpace::kPageSize;
    text.initialProtection = 0x05;
    mosaic::loader::SectionInfo code;
    code.name = "__text";
    code.segmentName = "__TEXT";
    code.virtualAddress = 0x1200U;
    code.size = 0x100U;
    code.flags = 0x80000400U; // S_ATTR_PURE_INSTRUCTIONS | S_ATTR_SOME_INSTRUCTIONS
    text.sections.push_back(code);
    image.segments.push_back(text);

    mosaic::loader::SegmentInfo data;
    data.name = "__DATA";
    data.virtualAddress = 0x2000U;
    data.virtualSize = GuestAddressSpace::kPageSize;
    data.initialProtection = 0x03;

    mosaic::loader::SectionInfo initializer;
    initializer.name = "__mod_init_func";
    initializer.segmentName = "__DATA";
    initializer.virtualAddress = 0x2100U;
    initializer.size = sizeof(uint32_t);
    data.sections.push_back(initializer);

    mosaic::loader::SectionInfo classList;
    classList.name = "__objc_classlist";
    classList.segmentName = "__DATA";
    classList.virtualAddress = 0x2200U;
    classList.size = sizeof(uint32_t);
    data.sections.push_back(classList);
    image.segments.push_back(data);

    image.functionStarts.push_back({.address = 0x1200U, .thumb = true});

    mosaic::loader::ExportedSymbol headerExport;
    headerExport.name = "__mh_execute_header";
    headerExport.imageOffset = 0U; // __TEXT base, deliberately outside __text
    headerExport.flags = 0U;
    image.exports.push_back(headerExport);

    mosaic::loader::ExportedSymbol exported;
    exported.name = "_target";
    exported.imageOffset = 0x201U; // preferred 0x1201, Thumb encoded
    exported.flags = 0U;
    image.exports.push_back(exported);

    GuestAddressSpace memory;
    assert(memory.map(runtimeText, GuestAddressSpace::kPageSize,
                      MemoryAccess::Read | MemoryAccess::Execute));
    assert(memory.map(runtimeData, GuestAddressSpace::kPageSize,
                      MemoryAccess::Read | MemoryAccess::Write));

    // __mod_init_func contains a pointer that dyld has already rebased.
    put32(memory, 0x40001100U, encodedRuntimeTarget);

    // Slid ObjC2 class-list entry -> class_t -> class_ro_t -> method_list_t.
    // All pointer fields below are already runtime addresses and therefore must
    // not receive the image slide a second time.
    put32(memory, 0x40001200U, 0x40001300U); // __objc_classlist[0]
    put32(memory, 0x40001300U + 0U, 0x40001300U); // self-isa
    put32(memory, 0x40001300U + 16U, 0x40001400U); // class_ro_t
    put32(memory, 0x40001400U + 20U, 0x40001500U); // baseMethods
    put32(memory, 0x40001500U + 0U, 12U); // method_t size
    put32(memory, 0x40001500U + 4U, 1U);  // count
    put32(memory, 0x40001500U + 8U, 0x40001600U);  // name (not dereferenced)
    put32(memory, 0x40001500U + 12U, 0x40001610U); // types (not dereferenced)
    put32(memory, 0x40001500U + 16U, encodedRuntimeTarget); // IMP

    std::vector<AOT32BlockKey> seeds;

    assert(AOT32SeedDiscovery::appendFunctionStarts(image, slide, seeds));
    expectThumbTarget(seeds, runtimeTarget);

    seeds.clear();
    assert(AOT32SeedDiscovery::appendExports(image, slide, seeds));
    expectThumbTarget(seeds, runtimeTarget);

    seeds.clear();
    assert(AOT32SeedDiscovery::appendModuleInitializers(
        memory, image, slide, seeds));
    expectThumbTarget(seeds, runtimeTarget);

    seeds.clear();
    ObjC32MetadataReport report;
    assert(AOT32SeedDiscovery::appendObjectiveCIMPs(
        memory, image, slide, seeds, &report));
    expectThumbTarget(seeds, runtimeTarget);
    assert(report.classListEntries == 1U);
    assert(report.classObjectsVisited == 1U);
    assert(report.methodListsVisited == 1U);
    assert(report.methodsVisited == 1U);

    // A wrong slide must not accidentally read preferred-address metadata.
    seeds.clear();
    assert(!AOT32SeedDiscovery::appendModuleInitializers(
        memory, image, 0, seeds));
    assert(seeds.empty());

    return 0;
}
