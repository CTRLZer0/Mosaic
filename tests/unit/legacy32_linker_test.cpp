/*
 * Mosaic — AOT32 linker contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AOT32Linker.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <span>

#include <AArch64Encoder.h>
#include <AOT32ExecutionABI.h>

using namespace mosaic::legacy32;

namespace {

uint32_t readWord(const AOT32Artifact& artifact, size_t byteOffset) {
    assert(byteOffset + 4U <= artifact.code.size());
    return static_cast<uint32_t>(artifact.code[byteOffset]) |
           (static_cast<uint32_t>(artifact.code[byteOffset + 1U]) << 8U) |
           (static_cast<uint32_t>(artifact.code[byteOffset + 2U]) << 16U) |
           (static_cast<uint32_t>(artifact.code[byteOffset + 3U]) << 24U);
}

}  // namespace

int main() {
    GuestAddressSpace memory;
    const auto rwx = MemoryAccess::Read | MemoryAccess::Write | MemoryAccess::Execute;
    assert(memory.map(0x1000U, GuestAddressSpace::kPageSize, rwx));
    assert(memory.map(0x3000U, GuestAddressSpace::kPageSize, rwx));
    assert(memory.map(0x5000U, GuestAddressSpace::kPageSize, rwx));
    assert(memory.map(0x7000U, GuestAddressSpace::kPageSize, rwx));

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
        // 3000: BL 3008
        // 3004: B 3004
        // 3008: B 3008
        constexpr std::array<uint8_t, 10> code = {
            0x00, 0xF0, 0x02, 0xF8,
            0xFE, 0xE7,
            0x00, 0xBF,
            0xFE, 0xE7,
        };
        assert(memory.write(0x3000U, std::span<const uint8_t>(code)));
    }

    {
        // 7000: CBZ r4,7008; false path loops at 7002; true path loops at 7008.
        constexpr std::array<uint8_t, 10> code = {
            0x14, 0xB1,
            0xFE, 0xE7,
            0x00, 0xBF,
            0x00, 0xBF,
            0xFE, 0xE7,
        };
        assert(memory.write(0x7000U, std::span<const uint8_t>(code)));
    }

    {
        // 5000: POP {r4,r5,pc}. The target is dynamic and is deliberately not
        // discovered by the static graph; runtime dispatch may select only an
        // already translated (PC,mode) block from the immutable artifact.
        constexpr std::array<uint8_t, 2> code = {0x30, 0xBD};
        assert(memory.write(0x5000U, std::span<const uint8_t>(code)));
    }

    assert(memory.protect(0x1000U, GuestAddressSpace::kPageSize,
                          MemoryAccess::Read | MemoryAccess::Execute));
    assert(memory.protect(0x3000U, GuestAddressSpace::kPageSize,
                          MemoryAccess::Read | MemoryAccess::Execute));
    assert(memory.protect(0x5000U, GuestAddressSpace::kPageSize,
                          MemoryAccess::Read | MemoryAccess::Execute));
    assert(memory.protect(0x7000U, GuestAddressSpace::kPageSize,
                          MemoryAccess::Read | MemoryAccess::Execute));

    const auto registers = AOT32RegisterMap::mosaicDefault();
    AOT32GraphBuildConfig buildConfig;
    buildConfig.maximumBlocks = 16;
    buildConfig.maximumInstructionsPerBlock = 16;
    buildConfig.maximumBytesPerBlock = 64;

    {
        AOT32CompiledGraph graph;
        assert(AOT32GraphBuilder::build(memory,
                                         {0x1000U, AOT32BlockMode::Thumb},
                                         buildConfig, registers, graph));

        AOT32Artifact artifact;
        AOT32LinkConfig linkConfig;
        linkConfig.guestPreferredBase = 0x1000U;
        assert(AOT32Linker::link(graph, registers, linkConfig, artifact));
        assert(AOT32Image::validate(artifact));
        assert((artifact.header.flags & kAOT32FlagEntryThumb) != 0);
        assert((artifact.header.flags & kAOT32FlagSharedEntryTrampoline) != 0);
        assert(artifact.header.guestEntryPoint == 0x1000U);

        const auto* entry = AOT32Image::findBlock(artifact, 0x1000U,
                                                  AOT32BlockMode::Thumb);
        const auto* target = AOT32Image::findBlock(artifact, 0x1008U,
                                                   AOT32BlockMode::Thumb);
        assert(entry != nullptr && target != nullptr);

        // ABI v3 trampoline: reserve 48 host-stack bytes and save x19-x24.
        assert(entry->hostCodeOffset == 26U * sizeof(uint32_t));
        assert(readWord(artifact, 0U) == 0xD100C3FFU);  // SUB SP,SP,#48
        assert(readWord(artifact, 4U) == 0xF90003F3U);  // STR x19,[SP]
        assert(readWord(artifact, 8U) == 0xF90007F4U);  // STR x20,[SP,#8]
        assert(readWord(artifact, 12U) == 0xF9000BF5U); // STR x21,[SP,#16]
        assert(readWord(artifact, 16U) == 0xF9000FF6U); // STR x22,[SP,#24]
        assert(readWord(artifact, 20U) == 0xF90013F7U); // STR x23,[SP,#32]
        assert(readWord(artifact, 24U) == 0xF90017F8U); // STR x24,[SP,#40]
        assert(readWord(artifact, static_cast<size_t>(entry->hostCodeOffset) - 4U) ==
               0xD61F0040U); // BR x2

        const size_t branchOffset = static_cast<size_t>(entry->hostCodeOffset) + 10U * 4U;
        uint32_t expectedBranch = 0;
        const int64_t relative = static_cast<int64_t>(target->hostCodeOffset) -
                                 static_cast<int64_t>(branchOffset);
        assert(AArch64Encoder::branch(relative, expectedBranch));
        assert(readWord(artifact, branchOffset) == expectedBranch);

        // Every runtime return restores x19-x24 and host SP before RET x30.
        const size_t svcEnd = static_cast<size_t>(target->hostCodeOffset + target->hostCodeSize);
        assert(readWord(artifact, svcEnd - 32U) == 0xF94003F3U);
        assert(readWord(artifact, svcEnd - 28U) == 0xF94007F4U);
        assert(readWord(artifact, svcEnd - 24U) == 0xF9400BF5U);
        assert(readWord(artifact, svcEnd - 20U) == 0xF9400FF6U);
        assert(readWord(artifact, svcEnd - 16U) == 0xF94013F7U);
        assert(readWord(artifact, svcEnd - 12U) == 0xF94017F8U);
        assert(readWord(artifact, svcEnd - 8U) == 0x9100C3FFU);
        assert(readWord(artifact, svcEnd - 4U) == 0xD65F03C0U);
    }

    {
        AOT32CompiledGraph graph;
        assert(AOT32GraphBuilder::build(memory,
                                         {0x3000U, AOT32BlockMode::Thumb},
                                         buildConfig, registers, graph));
        AOT32Artifact artifact;
        assert(AOT32Linker::link(graph, registers, {}, artifact));

        const auto* call = AOT32Image::findBlock(artifact, 0x3000U,
                                                  AOT32BlockMode::Thumb);
        const auto* target = AOT32Image::findBlock(artifact, 0x3008U,
                                                    AOT32BlockMode::Thumb);
        assert(call != nullptr && target != nullptr);
        assert(call->hostCodeSize == 8U);

        uint32_t expectedLR = 0;
        assert(AArch64Encoder::movz32(AOT32ExecutionABI::kGuestLR, 0x3005U, 0,
                                      expectedLR));
        assert(readWord(artifact, static_cast<size_t>(call->hostCodeOffset)) == expectedLR);

        uint32_t expectedBranch = 0;
        const int64_t relative = static_cast<int64_t>(target->hostCodeOffset) -
                                 static_cast<int64_t>(call->hostCodeOffset + 4U);
        assert(AArch64Encoder::branch(relative, expectedBranch));
        assert(readWord(artifact, static_cast<size_t>(call->hostCodeOffset) + 4U) ==
               expectedBranch);
    }

    {
        AOT32CompiledGraph graph;
        assert(AOT32GraphBuilder::build(memory,
                                         {0x7000U, AOT32BlockMode::Thumb},
                                         buildConfig, registers, graph));
        AOT32Artifact artifact;
        assert(AOT32Linker::link(graph, registers, {}, artifact));
        const auto* cbz = AOT32Image::findBlock(artifact, 0x7000U, AOT32BlockMode::Thumb);
        assert(cbz != nullptr && cbz->hostCodeSize == 12U);
        uint32_t expectedSkip = 0;
        assert(AArch64Encoder::compareBranchZero32(7U, 8, true, expectedSkip));
        assert(readWord(artifact, static_cast<size_t>(cbz->hostCodeOffset)) == expectedSkip);
    }

    {
        AOT32CompiledGraph graph;
        assert(AOT32GraphBuilder::build(memory,
                                         {0x5000U, AOT32BlockMode::Thumb},
                                         buildConfig, registers, graph));
        assert(graph.blocks.size() == 1U);
        assert(graph.blocks.front().emitted.terminal.op == AOT32IROp::PopRegisters);

        AOT32Artifact artifact;
        assert(AOT32Linker::link(graph, registers, {}, artifact));
        assert(AOT32Image::validate(artifact));
        const auto* pop = AOT32Image::findBlock(artifact, 0x5000U,
                                                 AOT32BlockMode::Thumb);
        assert(pop != nullptr);
        assert(pop->hostCodeSize > 10U * sizeof(uint32_t));
        const size_t end = static_cast<size_t>(pop->hostCodeOffset + pop->hostCodeSize);
        assert(readWord(artifact, end - 4U) == 0xD65F03C0U);
    }

    return 0;
}
