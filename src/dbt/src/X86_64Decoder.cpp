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

    bool advance(size_t count) {
        if (count > bytes_.size() - position_) return false;
        position_ += count;
        return true;
    }

    std::span<const uint8_t> remaining() const {
        return bytes_.subspan(position_);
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
           opcode == X86Opcode::JumpIndirect64 || opcode == X86Opcode::CallIndirect64 ||
           opcode == X86Opcode::JumpConditional || opcode == X86Opcode::Return ||
           opcode == X86Opcode::Syscall;
}

core::Status consumeModRM(Cursor& cursor, bool rexR, bool rexX, bool rexB,
                          X86ModRMOperand& operand) {
    auto status = X86AddressDecoder::decodeModRM(cursor.remaining(), rexR, rexX,
                                                rexB, operand);
    if (!status) return status;
    if (operand.bytesConsumed == 0 || !cursor.advance(operand.bytesConsumed)) {
        return invalid("x86 ModRM decoder consumed an invalid byte count");
    }
    return core::Status::ok();
}

void assignBinaryRMOperand(bool registerDestination,
                           const X86ModRMOperand& operand,
                           X86Instruction& instruction) {
    if (operand.registerDirect) {
        if (registerDestination) {
            instruction.destination = operand.reg;
            instruction.source = operand.rmRegister;
        } else {
            instruction.destination = operand.rmRegister;
            instruction.source = operand.reg;
        }
        return;
    }

    instruction.hasMemoryOperand = true;
    instruction.memory = operand.memory;
    if (registerDestination) {
        instruction.destination = operand.reg;
        instruction.memoryIsDestination = false;
    } else {
        instruction.source = operand.reg;
        instruction.memoryIsDestination = true;
    }
}

bool binaryALUOpcode(uint8_t opcode, X86Opcode& operation,
                     bool& registerDestination) {
    registerDestination = (opcode & 0x02U) != 0U;
    switch (opcode & ~0x02U) {
        case 0x01: operation = X86Opcode::Add64; return true;
        case 0x09: operation = X86Opcode::Or64; return true;
        case 0x21: operation = X86Opcode::And64; return true;
        case 0x29: operation = X86Opcode::Subtract64; return true;
        case 0x31: operation = X86Opcode::Xor64; return true;
        default: return false;
    }
}

bool immediateGroupALUOpcode(uint8_t extension, X86Opcode& operation) {
    switch (extension) {
        case 0U: operation = X86Opcode::Add64; return true;
        case 1U: operation = X86Opcode::Or64; return true;
        case 4U: operation = X86Opcode::And64; return true;
        case 5U: operation = X86Opcode::Subtract64; return true;
        case 6U: operation = X86Opcode::Xor64; return true;
        default: return false;
    }
}

bool accumulatorALUOpcode(uint8_t opcode, X86Opcode& operation) {
    switch (opcode) {
        case 0x05: operation = X86Opcode::Add64; return true;
        case 0x0d: operation = X86Opcode::Or64; return true;
        case 0x25: operation = X86Opcode::And64; return true;
        case 0x2d: operation = X86Opcode::Subtract64; return true;
        case 0x35: operation = X86Opcode::Xor64; return true;
        default: return false;
    }
}

core::Status readSignExtendedImmediate(Cursor& cursor, bool shortImmediate,
                                       uint64_t& immediate) {
    if (shortImmediate) {
        int8_t value = 0;
        if (!cursor.readLittle(value)) return invalid("x86 imm8 is truncated");
        immediate = static_cast<uint64_t>(static_cast<int64_t>(value));
        return core::Status::ok();
    }
    int32_t value = 0;
    if (!cursor.readLittle(value)) return invalid("x86 imm32 is truncated");
    immediate = static_cast<uint64_t>(static_cast<int64_t>(value));
    return core::Status::ok();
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
    const bool rexX = (rex & 0x02U) != 0;
    const bool rexB = (rex & 0x01U) != 0;

    X86Opcode aluOperation = X86Opcode::Nop;
    bool registerDestination = false;
    if (opcode == 0x90) {
        // Opcode 90 selects register zero. REX.W still exchanges RAX with
        // itself and is therefore a semantic NOP; only REX.B changes the
        // encoded register to R8 and introduces observable state changes.
        if (rexB) return unsupported("REX.B-prefixed opcode 90 XCHG is not implemented");
        instruction.opcode = X86Opcode::Nop;
    } else if (opcode >= 0xb8 && opcode <= 0xbf) {
        if (!rexW) return unsupported("x86 MOV immediate form is not 64-bit");
        uint64_t immediate = 0;
        if (!cursor.readLittle(immediate)) return invalid("x86 MOV imm64 is truncated");
        instruction.opcode = X86Opcode::MoveImmediate64;
        instruction.destination = registerFromIndex(
            static_cast<uint8_t>((opcode - 0xb8U) + (rexB ? 8U : 0U)));
        instruction.immediate = immediate;
        instruction.hasImmediateOperand = true;
    } else if (opcode == 0xc7) {
        if (!rexW) return unsupported("x86 MOV r/m,imm form is not 64-bit");
        X86ModRMOperand operand;
        auto status = consumeModRM(cursor, rexR, rexX, rexB, operand);
        if (!status) return status;
        if (operand.extension != 0U) {
            return unsupported("x86 C7 group opcode is not MOV /0");
        }
        int32_t immediate = 0;
        if (!cursor.readLittle(immediate)) return invalid("x86 MOV r/m64,imm32 is truncated");
        instruction.opcode = X86Opcode::MoveImmediate64;
        instruction.immediate = static_cast<uint64_t>(static_cast<int64_t>(immediate));
        instruction.hasImmediateOperand = true;
        if (operand.registerDirect) {
            instruction.destination = operand.rmRegister;
        } else {
            instruction.hasMemoryOperand = true;
            instruction.memoryIsDestination = true;
            instruction.memory = operand.memory;
        }
    } else if (opcode == 0x89 || opcode == 0x8b) {
        if (!rexW) return unsupported("x86 MOV r/m form is not 64-bit");
        X86ModRMOperand operand;
        auto status = consumeModRM(cursor, rexR, rexX, rexB, operand);
        if (!status) return status;
        if (operand.registerDirect) {
            instruction.opcode = X86Opcode::MoveRegister64;
            if (opcode == 0x89) {
                instruction.destination = operand.rmRegister;
                instruction.source = operand.reg;
            } else {
                instruction.destination = operand.reg;
                instruction.source = operand.rmRegister;
            }
        } else {
            instruction.hasMemoryOperand = true;
            instruction.memory = operand.memory;
            if (opcode == 0x89) {
                instruction.opcode = X86Opcode::MoveStore64;
                instruction.source = operand.reg;
            } else {
                instruction.opcode = X86Opcode::MoveLoad64;
                instruction.destination = operand.reg;
            }
        }
    } else if (opcode == 0x8d) {
        if (!rexW) return unsupported("x86 LEA form is not 64-bit");
        X86ModRMOperand operand;
        auto status = consumeModRM(cursor, rexR, rexX, rexB, operand);
        if (!status) return status;
        if (operand.registerDirect) {
            return unsupported("x86 LEA requires a memory addressing operand");
        }
        instruction.opcode = X86Opcode::Lea64;
        instruction.destination = operand.reg;
        instruction.hasMemoryOperand = true;
        instruction.memory = operand.memory;
    } else if (binaryALUOpcode(opcode, aluOperation, registerDestination)) {
        if (!rexW) return unsupported("x86 ALU r/m form is not 64-bit");
        X86ModRMOperand operand;
        auto status = consumeModRM(cursor, rexR, rexX, rexB, operand);
        if (!status) return status;
        instruction.opcode = aluOperation;
        assignBinaryRMOperand(registerDestination, operand, instruction);
    } else if (opcode == 0x39 || opcode == 0x3b || opcode == 0x85) {
        if (!rexW) return unsupported("x86 CMP/TEST r/m form is not 64-bit");
        X86ModRMOperand operand;
        auto status = consumeModRM(cursor, rexR, rexX, rexB, operand);
        if (!status) return status;
        instruction.opcode = opcode == 0x85 ? X86Opcode::Test64
                                            : X86Opcode::Compare64;
        assignBinaryRMOperand(opcode == 0x3b, operand, instruction);
    } else if (opcode == 0x81 || opcode == 0x83) {
        if (!rexW) return unsupported("x86 immediate group form is not 64-bit");
        X86ModRMOperand operand;
        auto status = consumeModRM(cursor, rexR, rexX, rexB, operand);
        if (!status) return status;

        if (operand.extension == 7U) {
            instruction.opcode = X86Opcode::CompareImmediate64;
        } else if (immediateGroupALUOpcode(operand.extension, aluOperation)) {
            instruction.opcode = aluOperation;
            instruction.hasImmediateOperand = true;
        } else {
            return unsupported("x86 immediate group opcode is not implemented");
        }

        if (operand.registerDirect) {
            instruction.destination = operand.rmRegister;
        } else {
            instruction.hasMemoryOperand = true;
            instruction.memoryIsDestination = true;
            instruction.memory = operand.memory;
        }
        status = readSignExtendedImmediate(cursor, opcode == 0x83,
                                           instruction.immediate);
        if (!status) return status;
    } else if (accumulatorALUOpcode(opcode, aluOperation) || opcode == 0x3d) {
        if (!rexW) return unsupported("x86 accumulator immediate form is not 64-bit");
        instruction.opcode = opcode == 0x3d ? X86Opcode::CompareImmediate64
                                            : aluOperation;
        instruction.destination = X86Register::RAX;
        instruction.hasImmediateOperand = opcode != 0x3d;
        auto status = readSignExtendedImmediate(cursor, false, instruction.immediate);
        if (!status) return status;
    } else if (opcode == 0x68 || opcode == 0x6a) {
        instruction.opcode = X86Opcode::PushImmediate64;
        instruction.hasImmediateOperand = true;
        auto status = readSignExtendedImmediate(cursor, opcode == 0x6a,
                                                instruction.immediate);
        if (!status) return status;
    } else if (opcode >= 0x50 && opcode <= 0x57) {
        instruction.opcode = X86Opcode::PushRegister64;
        instruction.source = registerFromIndex(
            static_cast<uint8_t>((opcode - 0x50U) + (rexB ? 8U : 0U)));
    } else if (opcode >= 0x58 && opcode <= 0x5f) {
        instruction.opcode = X86Opcode::PopRegister64;
        instruction.destination = registerFromIndex(
            static_cast<uint8_t>((opcode - 0x58U) + (rexB ? 8U : 0U)));
    } else if (opcode >= 0x70 && opcode <= 0x7f) {
        int8_t displacement = 0;
        if (!cursor.readLittle(displacement)) return invalid("x86 Jcc rel8 is truncated");
        instruction.opcode = X86Opcode::JumpConditional;
        instruction.condition = static_cast<X86Condition>(opcode & 0x0fU);
        instruction.length = static_cast<uint8_t>(cursor.position());
        if (!addRelativeTarget(pc, instruction.length, displacement, instruction.target)) {
            return invalid("x86 Jcc rel8 target overflows");
        }
        out = instruction;
        return core::Status::ok();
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
    } else if (opcode == 0xff) {
        X86ModRMOperand operand;
        auto status = consumeModRM(cursor, rexR, rexX, rexB, operand);
        if (!status) return status;
        if (operand.extension != 2U && operand.extension != 4U) {
            return unsupported("x86 FF group opcode is not an indirect CALL/JMP");
        }
        instruction.opcode = operand.extension == 2U ? X86Opcode::CallIndirect64
                                                     : X86Opcode::JumpIndirect64;
        if (operand.registerDirect) {
            instruction.source = operand.rmRegister;
        } else {
            instruction.hasMemoryOperand = true;
            instruction.memory = operand.memory;
        }
    } else if (opcode == 0xc9) {
        instruction.opcode = X86Opcode::Leave;
    } else if (opcode == 0xc3 || opcode == 0xc2) {
        instruction.opcode = X86Opcode::Return;
        if (opcode == 0xc2) {
            uint16_t stackAdjustment = 0;
            if (!cursor.readLittle(stackAdjustment)) return invalid("x86 RET imm16 is truncated");
            instruction.immediate = stackAdjustment;
            instruction.hasImmediateOperand = true;
        }
    } else if (opcode == 0x0f) {
        uint8_t second = 0;
        if (!cursor.read8(second)) return invalid("x86 two-byte opcode is truncated");
        if (second == 0x05) {
            instruction.opcode = X86Opcode::Syscall;
        } else if (second == 0x1f) {
            X86ModRMOperand operand;
            auto status = consumeModRM(cursor, rexR, rexX, rexB, operand);
            if (!status) return status;
            if (operand.extension != 0U) {
                return unsupported("x86 multi-byte NOP requires 0F 1F /0");
            }
            instruction.opcode = X86Opcode::Nop;
        } else if (second >= 0x80 && second <= 0x8f) {
            int32_t displacement = 0;
            if (!cursor.readLittle(displacement)) return invalid("x86 Jcc rel32 is truncated");
            instruction.opcode = X86Opcode::JumpConditional;
            instruction.condition = static_cast<X86Condition>(second & 0x0fU);
            instruction.length = static_cast<uint8_t>(cursor.position());
            if (!addRelativeTarget(pc, instruction.length, displacement,
                                   instruction.target)) {
                return invalid("x86 Jcc rel32 target overflows");
            }
            out = instruction;
            return core::Status::ok();
        } else {
            return unsupported("x86 two-byte opcode is not implemented");
        }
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
                case X86Opcode::JumpIndirect64:
                    block.exitKind = BlockExitKind::IndirectJump;
                    break;
                case X86Opcode::CallIndirect64:
                    block.exitKind = BlockExitKind::IndirectCall;
                    break;
                case X86Opcode::JumpConditional:
                    block.exitKind = BlockExitKind::ConditionalJump;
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
