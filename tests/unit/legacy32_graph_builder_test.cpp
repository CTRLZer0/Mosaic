/*
 * Mosaic — AOT32 graph discovery contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32GraphBuilder.h>
#include <mosaic/legacy32/AOT32SeedDiscovery.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <span>
#include <vector>

using namespace mosaic::legacy32;

namespace {

bool hasBlock(const AOT32CompiledGraph& graph, uint32_t pc, AOT32BlockMode mode) {
    for (const auto& block : graph.blocks) {
        if (block.key.guestPC == pc && block.key.mode == mode) return true;
    }
    return false;
}

mosaic::loader::SegmentInfo executableSegment(uint32_t address) {
    mosaic::loader::SegmentInfo segment;
    segment.name = "__TEXT";
    segment.virtualAddress = address;
    segment.virtualSize = GuestAddressSpace::kPageSize;
    segment.initialProtection = 5; // VM_PROT_READ | VM_PROT_EXECUTE
    return segment;
}

}  // namespace

int main() {
    GuestAddressSpace memory;
    const auto rwx = MemoryAccess::Read | MemoryAccess::Write | MemoryAccess::Execute;
    assert(memory.map(0x1000U, GuestAddressSpace::kPageSize, rwx));
    assert(memory.map(0x2000U, GuestAddressSpace::kPageSize, rwx));
    assert(memory.map(0x3000U, GuestAddressSpace::kPageSize, rwx));
    assert(memory.map(0x4000U, GuestAddressSpace::kPageSize,
                      MemoryAccess::Read | MemoryAccess::Write));

    {
        // 1000: MOVS r0,#1
        // 1002: B 1008
        // 1008: SVC #0x80
        // 100a: B 100a
        constexpr std::array<uint8_t, 12> code = {
            0x01, 0x20,
            0x01, 0xE0,
            0x00, 0xBF,
            0x00, 0xBF,
            0x80, 0xDF,
            0xFE, 0xE7,
        };
        assert(memory.write(0x1000U, std::span<const uint8_t>(code)));
    }

    {
        // 2000: CMP r0,#0
        // 2002: BNE 2008
        // 2004: B 2004     (conditional fallthrough block)
        // 2008: B 2008     (taken block)
        constexpr std::array<uint8_t, 10> code = {
            0x00, 0x28,
            0x01, 0xD1,
            0xFE, 0xE7,
            0x00, 0xBF,
            0xFE, 0xE7,
        };
        assert(memory.write(0x2000U, std::span<const uint8_t>(code)));
    }

    {
        // 3000: B 3000. This function is intentionally unreachable from the
        // normal CFG and can only enter the artifact through static metadata.
        constexpr std::array<uint8_t, 2> code = {0xFE, 0xE7};
        assert(memory.write(0x3000U, std::span<const uint8_t>(code)));
    }

    {
        // Two duplicate Thumb function pointers as an __mod_init_func array.
        constexpr std::array<uint8_t, 8> initializers = {
            0x01, 0x30, 0x00, 0x00,
            0x01, 0x30, 0x00, 0x00,
        };
        assert(memory.write(0x4000U, std::span<const uint8_t>(initializers)));
    }

    assert(memory.protect(0x1000U, GuestAddressSpace::kPageSize,
                          MemoryAccess::Read | MemoryAccess::Execute));
    assert(memory.protect(0x2000U, GuestAddressSpace::kPageSize,
                          MemoryAccess::Read | MemoryAccess::Execute));
    assert(memory.protect(0x3000U, GuestAddressSpace::kPageSize,
                          MemoryAccess::Read | MemoryAccess::Execute));

    const auto registers = AOT32RegisterMap::mosaicDefault();
    AOT32GraphBuildConfig config;
    config.maximumBlocks = 16;
    config.maximumInstructionsPerBlock = 16;
    config.maximumBytesPerBlock = 64;

    {
        AOT32CompiledGraph graph;
        const auto status = AOT32GraphBuilder::build(
            memory, {0x1000U, AOT32BlockMode::Thumb}, config, registers, graph);
        assert(status);
        assert(graph.blocks.size() == 3U);
        assert(graph.blocks[0].key.guestPC == 0x1000U);
        assert(graph.blocks[1].key.guestPC == 0x1008U);
        assert(graph.blocks[2].key.guestPC == 0x100AU);
        assert(graph.blocks[0].emitted.words.size() == 10U); // MOVS lowering
        assert(graph.blocks[0].emitted.terminal.op == AOT32IROp::BranchDirect);
        assert(graph.blocks[1].emitted.terminal.op == AOT32IROp::SupervisorCall);
        assert(graph.blocks[2].emitted.terminal.targetPC == 0x100AU);
    }

    {
        // LC_FUNCTION_STARTS-style metadata pre-seeds an otherwise unreachable
        // function. Duplicate seeds collapse into the same immutable block key.
        mosaic::loader::ImageInfo image;
        image.architecture = mosaic::loader::Architecture::Armv7;
        image.segments.push_back(executableSegment(0x3000U));
        image.functionStarts = {
            {0x3000U, true},
            {0x3000U, true},
        };

        auto seeded = config;
        assert(AOT32SeedDiscovery::appendFunctionStarts(image, seeded.staticSeeds));
        assert(seeded.staticSeeds.size() == 2U); // graph builder owns deduplication

        AOT32CompiledGraph graph;
        assert(AOT32GraphBuilder::build(memory,
                                         {0x1000U, AOT32BlockMode::Thumb},
                                         seeded, registers, graph));
        assert(graph.blocks.size() == 4U);
        assert(hasBlock(graph, 0x3000U, AOT32BlockMode::Thumb));
    }

    {
        // __mod_init_func is another indirect-entry source. The low address bit
        // carries historical Thumb state and is normalized before graph build.
        mosaic::loader::ImageInfo image;
        image.architecture = mosaic::loader::Architecture::Armv7;
        image.segments.push_back(executableSegment(0x3000U));

        mosaic::loader::SegmentInfo data;
        data.name = "__DATA";
        data.virtualAddress = 0x4000U;
        data.virtualSize = GuestAddressSpace::kPageSize;
        data.initialProtection = 3;
        mosaic::loader::SectionInfo section;
        section.name = "__mod_init_func";
        section.segmentName = "__DATA";
        section.virtualAddress = 0x4000U;
        section.size = 8U;
        data.sections.push_back(section);
        image.segments.push_back(data);

        auto seeded = config;
        assert(AOT32SeedDiscovery::appendModuleInitializers(memory, image,
                                                            seeded.staticSeeds));
        assert(seeded.staticSeeds.size() == 2U);
        assert(seeded.staticSeeds[0].guestPC == 0x3000U);
        assert(seeded.staticSeeds[0].mode == AOT32BlockMode::Thumb);

        AOT32CompiledGraph graph;
        assert(AOT32GraphBuilder::build(memory,
                                         {0x1000U, AOT32BlockMode::Thumb},
                                         seeded, registers, graph));
        assert(hasBlock(graph, 0x3000U, AOT32BlockMode::Thumb));
    }

    {
        // Invalid metadata never reaches graph discovery silently.
        mosaic::loader::ImageInfo image;
        image.architecture = mosaic::loader::Architecture::Armv7;
        image.segments.push_back(executableSegment(0x3000U));
        image.functionStarts = {{0x3002U, false}}; // ARM target must be 4-byte aligned
        std::vector<AOT32BlockKey> seeds;
        assert(!AOT32SeedDiscovery::appendFunctionStarts(image, seeds));
    }

    {
        AOT32CompiledGraph graph;
        const auto status = AOT32GraphBuilder::build(
            memory, {0x2000U, AOT32BlockMode::Thumb}, config, registers, graph);
        assert(status);
        assert(graph.blocks.size() == 3U);
        assert(graph.blocks[0].key.guestPC == 0x2000U);
        assert(graph.blocks[1].key.guestPC == 0x2004U);
        assert(graph.blocks[2].key.guestPC == 0x2008U);
        assert(graph.blocks[0].emitted.terminal.condition == AOT32Condition::NotEqual);
    }

    {
        AOT32CompiledGraph graph;
        auto bounded = config;
        bounded.maximumBlocks = 2;
        assert(!AOT32GraphBuilder::build(memory,
                                          {0x2000U, AOT32BlockMode::Thumb},
                                          bounded, registers, graph));
    }

    {
        AOT32CompiledGraph graph;
        assert(!AOT32GraphBuilder::build(memory,
                                          {0x5000U, AOT32BlockMode::Thumb},
                                          config, registers, graph));
    }

    return 0;
}
