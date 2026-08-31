/*
 * Mosaic — AOT32 linker contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32Linker.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <span>

#include <mosaic/legacy32/AArch64Encoder.h>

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
        // 3004: B 3004   (guest return address, Thumb bit becomes 1 in LR)
        // 3008: B 3008
        constexpr std::array<uint8_t, 10> code = {
            0x00, 0xF0, 0x02, 0xF8,
            0xFE, 0xE7,
            0x00, 0xBF,
            0xFE, 0xE7,
        };
        assert(memory.write(0x3000U, std::span<const uint8_t>(code)));
    }

    assert(memory.protect(0x1000U, GuestAddressSpace::kPageSize,
                          MemoryAccess::Read | MemoryAccess::Execute));
    assert(memory.protect(0x3000U, GuestAddressSpace::kPageSize,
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
        assert(entry->hostCodeOffset > 0U); // shared trampoline precedes block bodies

        // The final word immediately before the first body is BR x2 from the
        // shared state-loading trampoline.
        assert(readWord(artifact, static_cast<size_t>(entry->hostCodeOffset) - 4U) ==
               0xD61F0040U);

        // MOVS lowers to ten body words, followed by the direct branch fixup.
        const size_t branchOffset = static_cast<size_t>(entry->hostCodeOffset) + 10U * 4U;
        uint32_t expectedBranch = 0;
        const int64_t relative = static_cast<int64_t>(target->hostCodeOffset) -
                                 static_cast<int64_t>(branchOffset);
        assert(AArch64Encoder::branch(relative, expectedBranch));
        assert(readWord(artifact, branchOffset) == expectedBranch);

        const auto* svc = target;
        assert(readWord(artifact,
                        static_cast<size_t>(svc->hostCodeOffset + svc->hostCodeSize - 4U)) ==
               0xD65F03C0U); // external SVC boundary returns through host x30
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
        // Thumb call returns to 0x3004 with bit 0 set for BX LR interworking.
        assert(AArch64Encoder::movz32(AOT32ExecutionABI::kGuestLR, 0x3005U, 0,
                                      expectedLR));
        assert(readWord(artifact, call->hostCodeOffset) == expectedLR);

        uint32_t expectedBranch = 0;
        const int64_t relative = static_cast<int64_t>(target->hostCodeOffset) -
                                 static_cast<int64_t>(call->hostCodeOffset + 4U);
        assert(AArch64Encoder::branch(relative, expectedBranch));
        assert(readWord(artifact, static_cast<size_t>(call->hostCodeOffset) + 4U) ==
               expectedBranch);
    }

    return 0;
}
