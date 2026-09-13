/*
 * Mosaic — AOT32 basic-block decoder contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AOT32BlockDecoder.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <string>

using namespace mosaic::legacy32;

int main() {
    {
        // ARM NOP; B +0. The branch executes at 0x1004 and targets 0x100c
        // because ARM-state branches observe PC+8.
        constexpr std::array<uint8_t, 8> code = {
            0x00, 0xF0, 0x20, 0xE3,
            0x00, 0x00, 0x00, 0xEA,
        };
        AOT32IRBlock block;
        const auto status = AOT32BlockDecoder::decode(code, 0x1000U,
                                                       AOT32BlockMode::Arm, 8, block);
        assert(status);
        assert(block.guestPC == 0x1000U);
        assert(block.guestSize == 8U);
        assert(block.instructions.size() == 2U);
        assert(block.instructions[0].op == AOT32IROp::Nop);
        assert(block.instructions[1].op == AOT32IROp::BranchDirect);
        assert(block.instructions[1].targetPC == 0x100CU);
    }

    {
        // Thumb NOP; B.W +0. The 32-bit branch begins at 0x2002 and targets
        // its architectural PC (0x2006).
        constexpr std::array<uint8_t, 6> code = {
            0x00, 0xBF,
            0x00, 0xF0, 0x00, 0xB8,
        };
        AOT32IRBlock block;
        const auto status = AOT32BlockDecoder::decode(code, 0x2000U,
                                                       AOT32BlockMode::Thumb, 8, block);
        assert(status);
        assert(block.guestSize == 6U);
        assert(block.instructions.size() == 2U);
        assert(block.instructions[1].guestPC == 0x2002U);
        assert(block.instructions[1].guestSize == 4U);
        assert(block.instructions[1].targetPC == 0x2006U);
    }

    {
        // ITE EQ; MOV r0,#1; MOV r1,#2; B +0.
        // The two MOV encodings normally write NZ outside IT, but IT suppresses
        // their flag writes and assigns EQ then NE predicates respectively.
        constexpr std::array<uint8_t, 8> code = {
            0x0C, 0xBF,
            0x01, 0x20,
            0x02, 0x21,
            0x00, 0xE0,
        };
        AOT32IRBlock block;
        const auto status = AOT32BlockDecoder::decode(code, 0x3000U,
                                                       AOT32BlockMode::Thumb, 8, block);
        assert(status);
        assert(block.instructions.size() == 4U);
        assert(block.instructions[0].op == AOT32IROp::It);
        assert(block.instructions[1].op == AOT32IROp::MoveImmediate);
        assert(block.instructions[1].condition == AOT32Condition::Equal);
        assert(block.instructions[1].flagsWritten == 0U);
        assert(block.instructions[2].op == AOT32IROp::MoveImmediate);
        assert(block.instructions[2].condition == AOT32Condition::NotEqual);
        assert(block.instructions[2].flagsWritten == 0U);
        assert(block.instructions[3].condition == AOT32Condition::Always);
    }

    {
        // IT EQ; CMP r0,#0. CMP always writes NZCV even while predicated.
        constexpr std::array<uint8_t, 6> code = {
            0x08, 0xBF,
            0x00, 0x28,
            0x00, 0xE0,
        };
        AOT32IRBlock block;
        const auto status = AOT32BlockDecoder::decode(code, 0x4000U,
                                                       AOT32BlockMode::Thumb, 8, block);
        assert(status);
        assert(block.instructions[1].op == AOT32IROp::CompareImmediate);
        assert(block.instructions[1].condition == AOT32Condition::Equal);
        assert(block.instructions[1].flagsWritten == kAOT32FlagsNZCV);
    }

    {
        // A branch is only legal as the final instruction of an IT block. Here
        // ITE EQ still has two governed instructions, so branching immediately
        // must fail closed during preparation.
        constexpr std::array<uint8_t, 6> code = {
            0x0C, 0xBF,
            0x00, 0xE0,
            0x00, 0xBF,
        };
        AOT32IRBlock block;
        assert(!AOT32BlockDecoder::decode(code, 0x5000U,
                                           AOT32BlockMode::Thumb, 8, block));
    }

    {
        // Thumb-2 prefix without its second halfword must fail as truncated.
        constexpr std::array<uint8_t, 2> code = {0x00, 0xF0};
        AOT32IRBlock block;
        assert(!AOT32BlockDecoder::decode(code, 0x2000U,
                                           AOT32BlockMode::Thumb, 8, block));
    }

    {
        // The builder never invents an arbitrary fallthrough split when its
        // instruction budget is exhausted before a control-flow boundary.
        constexpr std::array<uint8_t, 4> code = {
            0x00, 0xBF,
            0x00, 0xBF,
        };
        AOT32IRBlock block;
        assert(!AOT32BlockDecoder::decode(code, 0x2000U,
                                           AOT32BlockMode::Thumb, 1, block));
    }

    {
        constexpr std::array<uint8_t, 4> unsupported = {
            0x00, 0x40, // ANDS r0,r0 -- not implemented yet
            0x00, 0xE0,
        };
        AOT32IRBlock block;
        const auto status = AOT32BlockDecoder::decode(unsupported, 0x2000U,
                                                       AOT32BlockMode::Thumb, 8, block);
        assert(!status);
        assert(status.message.find("Thumb decode failed at 0x00002000") != std::string::npos);
        assert(status.message.find("opcode 0x4000") != std::string::npos);
    }

    {
        // The failing instruction PC must be reported, not just the block entry.
        constexpr std::array<uint8_t, 8> code = {
            0x00, 0xF0, 0x20, 0xE3, // ARM NOP
            0x00, 0x00, 0x00, 0xE6, // unsupported media encoding
        };
        AOT32IRBlock block;
        const auto status = AOT32BlockDecoder::decode(code, 0x6000U,
                                                       AOT32BlockMode::Arm, 8, block);
        assert(!status);
        assert(status.message.find("ARM decode failed at 0x00006004") != std::string::npos);
        assert(status.message.find("opcode 0xe6000000") != std::string::npos);
    }

    return 0;
}
