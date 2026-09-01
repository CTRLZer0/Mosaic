/*
 * Mosaic — bounded x86-64 instruction decoder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/X86_64Decoder.h>

#include <cstring>
#include <limits>
#include <utility>

namespace mosaic::dbt {
namespace {

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

class Cursor {
public:
    explicit Cursor(std::span<const uint8_t> bytes)
        : bytes_(bytes.first(bytes.size() < kX86MaximumInstructionLength
                                 ? bytes.size()
                                 : kX86MaximumInstructionLength)) {}

    bool read8(uint8_t& value) {
        if (position_ >= bytes_.size()) return false;
        value = bytes_[position_++];
        return true;
    }

    bool peek8(uint8_t& value) const {
        if (position_ >= bytes_.size()) return false;
        value = bytes_[position_];
        return true;
    }

    template <typename T>
    bool readLittle(T& value) {
        if (sizeof(T) > bytes_.size() - position_) return false;
        std::memcpy(&value, bytes_.data() + position_, sizeof(T));
        position_ += sizeof(T);
        return true;
    }

    size_t position() const { return position_; }

private:
    std::span<const uint8_t> bytes_;
    size_t position_ = 0;
};

bool addRelativeTarget(uint64_t pc, uint8_t length, int64_t displacement,
                       uint64_t& target) {
    if (pc > std::numeric_limits<uint64_t>::max() - length) return false;
    const uint64_t base = pc + length;
    if (displacement >= 0) {
        const uint64_t positive = static_cast<uint64_t>(displacement);
        if (positive > std::numeric_limits<uint64_t>::max() - base) return false;
        target = base + positive;
        return true;
    }
    const uint64_t magnitude = static_cast<uint64_t>(-(displacement + 1)) + 1;
    if (magnitude > base) return false;
    target = base - magnitude;
    return true;
}

X86Register registerFromIndex(uint8_t index) {
    return index < 16 ? static_cast<X86Register>(index) : X86Register::None;
}

bool isTerminator(X86Opcode opcode) {
    return opcode == X86Opcode::JumpRelative || opcode == X86Opcode::CallRelative ||
           opcode == X86Opcode::Return || opcode == X86Opcode::Syscall;
}

}  // namespace

core::Status X86_64Decoder::decodeOne(std::span<const uint8_t> bytes, uint64_t pc,
                                      X86Instruction& out) const {
    if (bytes.empty()) return invalid("x86-64 instruction is truncated");

    Cursor cursor(bytes);
    uint8_t rex = 0;
    uint8_t next = 0;
    while (cursor.peek8(next) && next >= 0x40 && next <= 0x4f) {
        if (!cursor.read8(rex)) return invalid("x86-64 REX prefix is truncated");
    }

    uint8_t opcode = 0;
    if (!cursor.read8(opcode)) return invalid("x86-64 opcode is truncated");

    X86Instruction instruction;
    instruction.pc = pc;
    const bool rexW = (rex & 0x08U) != 0;
    const bool rexR = (rex & 0x04U) != 0;
    const bool rexB = (rex & 0x01U) != 0;

    if (opcode == 0x90) {
        // REX.B + 90 is an XCHG encoding, not a NOP. Keep the first frontend
        // deliberately strict instead of silently dropping register effects.
        if (rex != 0) return unsupported("REX-prefixed opcode 90 is not implemented");
        instruction.opcode = X86Opcode::Nop;
    } else if (opcode >= 0xb8 && opcode <= 0xbf) {
        if (!rexW) return unsupported("x86 MOV immediate form is not 64-bit");
        uint64_t immediate = 0;
        if (!cursor.readLittle(immediate)) return invalid("x86 MOV imm64 is truncated");
        instruction.opcode = X86Opcode::MoveImmediate64;
        instruction.destination = registerFromIndex(
            static_cast<uint8_t>((opcode - 0xb8U) + (rexB ? 8U : 0U)));
        instruction.immediate = immediate;
    } else if (opcode == 0x89 || opcode == 0x8b) {
        if (!rexW) return unsupported("x86 MOV register form is not 64-bit");
        uint8_t modrm = 0;
        if (!cursor.read8(modrm)) return invalid("x86 MOV ModRM is truncated");
        if ((modrm >> 6U) != 3U) {
            return unsupported("x86 MOV memory addressing is not implemented yet");
        }
        const auto reg = registerFromIndex(
            static_cast<uint8_t>(((modrm >> 3U) & 7U) + (rexR ? 8U : 0U)));
        const auto rm = registerFromIndex(
            static_cast<uint8_t>((modrm & 7U) + (rexB ? 8U : 0U)));
        instruction.opcode = X86Opcode::MoveRegister64;
        if (opcode == 0x89) {
            instruction.destination = rm;
            instruction.source = reg;
        } else {
            instruction.destination = reg;
            instruction.source = rm;
        }
    } else if (opcode == 0x8d) {
        if (!rexW) return unsupported("x86 LEA form is not 64-bit");
        uint8_t modrm = 0;
        if (!cursor.read8(modrm)) return invalid("x86 LEA ModRM is truncated");
        const uint8_t mod = modrm >> 6U;
        const uint8_t rm = modrm & 7U;
        if (mod != 0U || rm != 5U || rexB) {
            return unsupported("only RIP-relative x86 LEA is implemented");
        }
        int32_t displacement = 0;
        if (!cursor.readLittle(displacement)) return invalid("x86 LEA disp32 is truncated");
        instruction.opcode = X86Opcode::LeaRipRelative;
        instruction.destination = registerFromIndex(
            static_cast<uint8_t>(((modrm >> 3U) & 7U) + (rexR ? 8U : 0U)));
        instruction.length = static_cast<uint8_t>(cursor.position());
        if (!addRelativeTarget(pc, instruction.length, displacement, instruction.immediate)) {
            return invalid("x86 RIP-relative address overflows");
        }
        out = instruction;
        return core::Status::ok();
    } else if (opcode >= 0x50 && opcode <= 0x57) {
        instruction.opcode = X86Opcode::PushRegister64;
        instruction.source = registerFromIndex(
            static_cast<uint8_t>((opcode - 0x50U) + (rexB ? 8U : 0U)));
    } else if (opcode >= 0x58 && opcode <= 0x5f) {
        instruction.opcode = X86Opcode::PopRegister64;
        instruction.destination = registerFromIndex(
            static_cast<uint8_t>((opcode - 0x58U) + (rexB ? 8U : 0U)));
    } else if (opcode == 0xe8 || opcode == 0xe9) {
        int32_t displacement = 0;
        if (!cursor.readLittle(displacement)) return invalid("x86 rel32 branch is truncated");
        instruction.opcode = opcode == 0xe8 ? X86Opcode::CallRelative
                                            : X86Opcode::JumpRelative;
        instruction.length = static_cast<uint8_t>(cursor.position());
        if (!addRelativeTarget(pc, instruction.length, displacement, instruction.target)) {
            return invalid("x86 rel32 branch target overflows");
        }
        out = instruction;
        return core::Status::ok();
    } else if (opcode == 0xeb) {
        int8_t displacement = 0;
        if (!cursor.readLittle(displacement)) return invalid("x86 rel8 branch is truncated");
        instruction.opcode = X86Opcode::JumpRelative;
        instruction.length = static_cast<uint8_t>(cursor.position());
        if (!addRelativeTarget(pc, instruction.length, displacement, instruction.target)) {
            return invalid("x86 rel8 branch target overflows");
        }
        out = instruction;
        return core::Status::ok();
    } else if (opcode == 0xc3) {
        instruction.opcode = X86Opcode::Return;
    } else if (opcode == 0x0f) {
        uint8_t second = 0;
        if (!cursor.read8(second)) return invalid("x86 two-byte opcode is truncated");
        if (second != 0x05) return unsupported("x86 two-byte opcode is not implemented");
        instruction.opcode = X86Opcode::Syscall;
    } else {
        return unsupported("x86-64 opcode is not implemented by the experimental frontend");
    }

    if (cursor.position() == 0 || cursor.position() > kX86MaximumInstructionLength) {
        return invalid("x86-64 instruction length is invalid");
    }
    instruction.length = static_cast<uint8_t>(cursor.position());
    out = instruction;
    return core::Status::ok();
}

core::Status X86_64Decoder::decodeBlock(std::span<const uint8_t> bytes, uint64_t pc,
                                        size_t maxInstructions,
                                        X86DecodedBlock& out) const {
    if (maxInstructions == 0) {
        return invalid("x86 block instruction limit must be non-zero");
    }

    X86DecodedBlock block;
    block.guestPC = pc;
    size_t offset = 0;
    while (offset < bytes.size() && block.instructions.size() < maxInstructions) {
        if (offset > std::numeric_limits<uint64_t>::max() - pc) {
            return invalid("x86 block PC overflows");
        }
        X86Instruction instruction;
        auto status = decodeOne(bytes.subspan(offset), pc + offset, instruction);
        if (!status) return status;
        if (instruction.length == 0 || instruction.length > bytes.size() - offset) {
            return invalid("x86 decoder returned an invalid instruction length");
        }
        offset += instruction.length;
        block.instructions.push_back(instruction);

        if (isTerminator(instruction.opcode)) {
            switch (instruction.opcode) {
                case X86Opcode::JumpRelative:
                    block.exitKind = BlockExitKind::DirectJump;
                    block.exitTarget = instruction.target;
                    break;
                case X86Opcode::CallRelative:
                    block.exitKind = BlockExitKind::DirectCall;
                    block.exitTarget = instruction.target;
                    break;
                case X86Opcode::Return:
                    block.exitKind = BlockExitKind::Return;
                    break;
                case X86Opcode::Syscall:
                    block.exitKind = BlockExitKind::Syscall;
                    block.exitTarget = pc + offset;
                    break;
                default:
                    break;
            }
            block.guestSize = static_cast<uint32_t>(offset);
            out = std::move(block);
            return core::Status::ok();
        }
    }

    if (offset == 0 || offset > std::numeric_limits<uint32_t>::max()) {
        return invalid("x86 block length is invalid");
    }
    block.guestSize = static_cast<uint32_t>(offset);
    if (pc > std::numeric_limits<uint64_t>::max() - offset) {
        return invalid("x86 block fallthrough target overflows");
    }
    block.exitKind = BlockExitKind::Fallthrough;
    block.exitTarget = pc + offset;
    out = std::move(block);
    return core::Status::ok();
}

}  // namespace mosaic::dbt
