/*
 * Mosaic — XIR register usage analysis
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XIRRegisterUsage.h>

namespace mosaic::exec {
namespace {

[[nodiscard]] constexpr uint32_t registerBit(uint32_t index) noexcept {
    return index < 32 ? (uint32_t{1} << index) : 0;
}

void readRegister(XIRRegisterUsage& usage,
                  uint32_t& writtenMask,
                  uint32_t index) noexcept {
    const uint32_t bit = registerBit(index);
    usage.readMask |= bit;
    if ((writtenMask & bit) == 0) usage.liveInMask |= bit;
}

void writeRegister(XIRRegisterUsage& usage,
                   uint32_t& writtenMask,
                   uint32_t index) noexcept {
    const uint32_t bit = registerBit(index);
    usage.writeMask |= bit;
    writtenMask |= bit;
}

}  // namespace

XIRRegisterUsage analyzeXIRRegisterUsage(
    std::span<const XIRInstruction> program) noexcept {
    XIRRegisterUsage usage;
    uint32_t writtenMask = 0;
    bool predicateWritten = false;

    for (const auto& instruction : program) {
        switch (static_cast<XIROpcode>(instruction.opcode)) {
            case XIROpcode::Nop:
            case XIROpcode::Halt:
                break;

            case XIROpcode::MoveImmediate:
                writeRegister(usage, writtenMask, instruction.destination);
                break;

            case XIROpcode::Move:
                readRegister(usage, writtenMask, instruction.source0);
                writeRegister(usage, writtenMask, instruction.destination);
                break;

            case XIROpcode::Add:
            case XIROpcode::Subtract:
            case XIROpcode::BitAnd:
            case XIROpcode::BitOr:
            case XIROpcode::BitXor:
            case XIROpcode::ShiftLeft:
            case XIROpcode::ShiftRight:
                readRegister(usage, writtenMask, instruction.source0);
                readRegister(usage, writtenMask, instruction.source1);
                writeRegister(usage, writtenMask, instruction.destination);
                break;

            case XIROpcode::Load64:
                readRegister(usage, writtenMask, instruction.source0);
                writeRegister(usage, writtenMask, instruction.destination);
                break;

            case XIROpcode::Store64:
                readRegister(usage, writtenMask, instruction.source0);
                readRegister(usage, writtenMask, instruction.source1);
                break;

            case XIROpcode::CompareEqual:
                readRegister(usage, writtenMask, instruction.source0);
                readRegister(usage, writtenMask, instruction.source1);
                usage.writesPredicate = true;
                predicateWritten = true;
                break;

            case XIROpcode::BranchIf:
                usage.readsPredicate = true;
                if (!predicateWritten) usage.predicateLiveIn = true;
                break;
        }
    }

    return usage;
}

}  // namespace mosaic::exec
