/*
 * Mosaic — legacy iOS ARM32 AOT basic-block decoder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. See docs/legacy32/PROVENANCE.md.
 */
#include <AOT32BlockDecoder.h>

#include <limits>
#include <string>

#include <Arm32Decoder.h>

namespace mosaic::legacy32 {
namespace {

uint16_t readLE16(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint16_t>(bytes[offset]) |
           static_cast<uint16_t>(static_cast<uint16_t>(bytes[offset + 1U]) << 8U);
}

uint32_t readLE32(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint32_t>(readLE16(bytes, offset)) |
           (static_cast<uint32_t>(readLE16(bytes, offset + 2U)) << 16U);
}

core::Status truncated(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool inITBlock(uint8_t state) {
    return (state & 0x0FU) != 0;
}

bool lastInITBlock(uint8_t state) {
    return (state & 0x0FU) == 0x08U;
}

AOT32Condition currentITCondition(uint8_t state) {
    return static_cast<AOT32Condition>((state >> 4U) & 0x0FU);
}

void advanceITState(uint8_t& state) {
    if ((state & 0x07U) == 0) {
        state = 0;
        return;
    }
    state = static_cast<uint8_t>((state & 0xE0U) | ((state << 1U) & 0x1FU));
}

void appendHex(std::string& out, uint32_t value, unsigned digits) {
    constexpr char hex[] = "0123456789abcdef";
    for (int shift = static_cast<int>((digits - 1U) * 4U); shift >= 0; shift -= 4) {
        out.push_back(hex[(value >> shift) & 0xFU]);
    }
}

core::Status instructionFailure(core::Status status, uint32_t pc, uint32_t opcode,
                                uint8_t size, AOT32BlockMode mode) {
    if (status) return status;
    std::string message = mode == AOT32BlockMode::Arm ? "ARM" : "Thumb";
    message += " decode failed at 0x";
    appendHex(message, pc, 8U);
    message += " opcode 0x";
    appendHex(message, opcode, size == 2U ? 4U : 8U);
    message += ": ";
    message += status.message;
    return core::Status::error(status.code, std::move(message));
}

}  // namespace

core::Status AOT32BlockDecoder::decode(std::span<const uint8_t> bytes,
                                        uint32_t guestPC,
                                        AOT32BlockMode mode,
                                        size_t maxInstructions,
                                        AOT32IRBlock& out) {
    out = {};
    out.guestPC = guestPC;
    out.mode = mode;

    if (bytes.empty()) return truncated("AOT32 basic block has no instruction bytes");
    if (maxInstructions == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "AOT32 basic-block instruction budget is zero");
    }
    if (mode != AOT32BlockMode::Arm && mode != AOT32BlockMode::Thumb) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "AOT32 basic block has invalid instruction mode");
    }

    const uint32_t alignment = mode == AOT32BlockMode::Thumb ? 2U : 4U;
    if ((guestPC & (alignment - 1U)) != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "AOT32 basic-block PC is not aligned for its mode");
    }

    size_t cursor = 0;
    uint32_t pc = guestPC;
    uint8_t itState = 0;
    out.instructions.reserve(maxInstructions);

    for (size_t index = 0; index < maxInstructions; ++index) {
        AOT32IRInstruction instruction;
        core::Status status;
        size_t instructionSize = 0;

        uint32_t opcode = 0U;
        if (mode == AOT32BlockMode::Arm) {
            instructionSize = 4;
            if (bytes.size() - cursor < instructionSize) {
                return truncated("ARM basic block ends in a partial instruction");
            }
            opcode = readLE32(bytes, cursor);
            status = Arm32Decoder::decodeArm(pc, opcode, instruction);
        } else {
            instructionSize = 2;
            if (bytes.size() - cursor < instructionSize) {
                return truncated("Thumb basic block ends in a partial halfword");
            }
            const uint16_t first = readLE16(bytes, cursor);
            instructionSize = Arm32Decoder::thumbInstructionSize(first);
            if (bytes.size() - cursor < instructionSize) {
                return truncated("Thumb basic block ends in a partial Thumb-2 instruction");
            }
            if (instructionSize == 2U) {
                opcode = first;
                status = Arm32Decoder::decodeThumb16(pc, first, instruction);
            } else {
                const uint16_t second = readLE16(bytes, cursor + 2U);
                opcode = (static_cast<uint32_t>(first) << 16U) | second;
                status = Arm32Decoder::decodeThumb32(pc, first, second, instruction);
            }
        }
        if (!status) return instructionFailure(status, pc, opcode,
                                                static_cast<uint8_t>(instructionSize), mode);
        if (instruction.guestSize != instructionSize) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "ARM32 decoder returned inconsistent instruction size");
        }

        const bool insideIT = inITBlock(itState);
        const bool lastIT = lastInITBlock(itState);

        if (instruction.op == AOT32IROp::It) {
            if (mode != AOT32BlockMode::Thumb || insideIT) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "nested or non-Thumb IT instruction");
            }
            itState = static_cast<uint8_t>(instruction.immediate & 0xFFU);
        } else if (insideIT) {
            // Thumb instructions inside IT inherit the current IT condition.
            // Encodings with an independent explicit condition are rejected;
            // combining both would be architecturally invalid/unpredictable.
            if (instruction.condition != AOT32Condition::Always) {
                return core::Status::error(core::StatusCode::Unsupported,
                                           "explicitly conditional instruction inside Thumb IT block");
            }
            instruction.condition = currentITCondition(itState);
            if (instruction.flagPolicy == AOT32FlagPolicy::OutsideIT) {
                instruction.flagsWritten = 0;
            }
            if (instruction.terminatesBasicBlock() && !lastIT) {
                return core::Status::error(core::StatusCode::Unsupported,
                                           "control flow before final instruction of Thumb IT block");
            }
            advanceITState(itState);
        }

        out.instructions.push_back(instruction);
        cursor += instructionSize;
        if (cursor > std::numeric_limits<uint32_t>::max()) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "AOT32 basic-block size exceeds guest address width");
        }
        out.guestSize = static_cast<uint32_t>(cursor);

        if (instruction.terminatesBasicBlock()) return core::Status::ok();

        if (pc > std::numeric_limits<uint32_t>::max() - instructionSize) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "AOT32 basic-block PC overflows guest address space");
        }
        pc += static_cast<uint32_t>(instructionSize);
    }

    return core::Status::error(core::StatusCode::Unsupported,
                               inITBlock(itState)
                                   ? "AOT32 block budget ended inside a Thumb IT block"
                                   : "AOT32 basic block exceeded instruction budget before a boundary");
}

}  // namespace mosaic::legacy32
