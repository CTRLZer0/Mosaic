/*
 * Mosaic — generic guest-to-host block translation engine.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslationEngine.h>

#include <limits>
#include <utility>

#include <mosaic/codegen/AArch64Encoder.h>
#include <mosaic/exec/AArch64ExecutionABI.h>

namespace mosaic::dbt {
namespace {

using codegen::AArch64Encoder;
using codegen::emitMoveImmediate64;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

bool is64Bit(X86OperandWidth width) {
    return width == X86OperandWidth::Bits64;
}

uint64_t normalizedImmediate(X86OperandWidth width, uint64_t value) {
    return is64Bit(width) ? value : static_cast<uint32_t>(value);
}

core::Status hostRegisterFor(const RegisterAssignment& assignment,
                             X86Register guest, uint8_t& host) {
    const uint8_t index = static_cast<uint8_t>(guest);
    if (guest == X86Register::None || index >= assignment.gpr.size()) {
        return invalid("translated x86 instruction references an invalid register");
    }
    host = assignment.gpr[index];
    return core::Status::ok();
}

core::Status appendWord(core::Status status, uint32_t word,
                        std::vector<uint32_t>& words) {
    if (!status) return status;
    words.push_back(word);
    return core::Status::ok();
}

core::Status copyRegister64(uint8_t destination, uint8_t source,
                            std::vector<uint32_t>& words) {
    uint32_t word = 0;
    return appendWord(AArch64Encoder::orr64(destination, 31U, source, word),
                      word, words);
}

core::Status copyIntegerRegister(X86OperandWidth width,
                                 uint8_t destination,
                                 uint8_t source,
                                 std::vector<uint32_t>& words) {
    uint32_t word = 0;
    return appendWord(
        is64Bit(width) ? AArch64Encoder::orr64(destination, 31U, source, word)
                       : AArch64Encoder::orr32(destination, 31U, source, word),
        word, words);
}

core::Status materializeHostAddress(uint8_t guestAddressRegister,
                                    std::vector<uint32_t>& words) {
    uint32_t word = 0;
    return appendWord(
        AArch64Encoder::addRegister64(exec::kAArch64AddressScratchRegister,
                                      guestAddressRegister,
                                      exec::kAArch64GuestAddressBiasRegister,
                                      word),
        word, words);
}

bool addSignedAddress(uint64_t base, int64_t displacement, uint64_t& out) {
    if (displacement >= 0) {
        const uint64_t positive = static_cast<uint64_t>(displacement);
        if (positive > std::numeric_limits<uint64_t>::max() - base) return false;
        out = base + positive;
        return true;
    }
    const uint64_t magnitude = static_cast<uint64_t>(-(displacement + 1)) + 1U;
    if (magnitude > base) return false;
    out = base - magnitude;
    return true;
}

core::Status addSignedOffset(uint8_t destination, int64_t displacement,
                             std::vector<uint32_t>& words) {
    if (displacement == 0) return core::Status::ok();

    uint32_t word = 0;
    if (displacement > 0 && displacement <= 0x0fff) {
        return appendWord(
            AArch64Encoder::addImmediate64(destination, destination,
                                           static_cast<uint16_t>(displacement), word),
            word, words);
    }
    if (displacement < 0) {
        const uint64_t magnitude = static_cast<uint64_t>(-(displacement + 1)) + 1U;
        if (magnitude <= 0x0fffU) {
            return appendWord(
                AArch64Encoder::subImmediate64(destination, destination,
                                               static_cast<uint16_t>(magnitude), word),
                word, words);
        }
    }

    auto status = emitMoveImmediate64(exec::kAArch64DynamicTargetRegister,
                                      static_cast<uint64_t>(displacement), words);
    if (!status) return status;
    return appendWord(
        AArch64Encoder::addRegister64(destination, destination,
                                      exec::kAArch64DynamicTargetRegister, word),
        word, words);
}

core::Status scaleShift(uint8_t scale, uint8_t& shift) {
    switch (scale) {
        case 1U: shift = 0U; return core::Status::ok();
        case 2U: shift = 1U; return core::Status::ok();
        case 4U: shift = 2U; return core::Status::ok();
        case 8U: shift = 3U; return core::Status::ok();
        default: return invalid("x86 memory operand has an invalid SIB scale");
    }
}

core::Status emitEffectiveGuestAddress(const X86MemoryAddress& memory,
                                       const X86Instruction& instruction,
                                       const RegisterAssignment& assignment,
                                       std::vector<uint32_t>& words) {
    const uint8_t address = exec::kAArch64AddressScratchRegister;
    if (memory.ripRelative) {
        if (memory.base != X86Register::None || memory.index != X86Register::None ||
            instruction.pc > std::numeric_limits<uint64_t>::max() - instruction.length) {
            return invalid("x86 RIP-relative memory operand is malformed");
        }
        uint64_t target = 0;
        if (!addSignedAddress(instruction.pc + instruction.length,
                              memory.displacement, target)) {
            return invalid("x86 RIP-relative effective address overflows");
        }
        return emitMoveImmediate64(address, target, words);
    }

    bool initialized = false;
    if (memory.base != X86Register::None) {
        uint8_t base = 0;
        auto status = hostRegisterFor(assignment, memory.base, base);
        if (!status) return status;
        status = copyRegister64(address, base, words);
        if (!status) return status;
        initialized = true;
    }

    if (memory.index != X86Register::None) {
        uint8_t index = 0;
        uint8_t shift = 0;
        auto status = hostRegisterFor(assignment, memory.index, index);
        if (!status) return status;
        status = scaleShift(memory.scale, shift);
        if (!status) return status;
        if (!initialized) {
            status = emitMoveImmediate64(address, 0, words);
            if (!status) return status;
            initialized = true;
        }
        uint32_t word = 0;
        status = appendWord(
            AArch64Encoder::addRegisterShifted64(address, address, index, shift, word),
            word, words);
        if (!status) return status;
    }

    if (!initialized) {
        return emitMoveImmediate64(address,
                                   static_cast<uint64_t>(memory.displacement), words);
    }
    return addSignedOffset(address, memory.displacement, words);
}

core::Status materializeMemoryHostAddress(const X86MemoryAddress& memory,
                                          const X86Instruction& instruction,
                                          const RegisterAssignment& assignment,
                                          std::vector<uint32_t>& words) {
    auto status = emitEffectiveGuestAddress(memory, instruction, assignment, words);
    if (!status) return status;
    uint32_t word = 0;
    return appendWord(
        AArch64Encoder::addRegister64(exec::kAArch64AddressScratchRegister,
                                      exec::kAArch64AddressScratchRegister,
                                      exec::kAArch64GuestAddressBiasRegister, word),
        word, words);
}

core::Status loadMemoryOperand(const X86Instruction& instruction,
                               const RegisterAssignment& assignment,
                               uint8_t target,
                               std::vector<uint32_t>& words) {
    auto status = materializeMemoryHostAddress(instruction.memory, instruction,
                                               assignment, words);
    if (!status) return status;
    uint32_t word = 0;
    return appendWord(
        is64Bit(instruction.width)
            ? AArch64Encoder::load64(target, exec::kAArch64AddressScratchRegister, 0U, word)
            : AArch64Encoder::load32(target, exec::kAArch64AddressScratchRegister, 0U, word),
        word, words);
}

core::Status storeIntegerValue(X86OperandWidth width,
                               uint8_t source,
                               std::vector<uint32_t>& words) {
    uint32_t word = 0;
    return appendWord(
        is64Bit(width)
            ? AArch64Encoder::store64(source, exec::kAArch64AddressScratchRegister, 0U, word)
            : AArch64Encoder::store32(source, exec::kAArch64AddressScratchRegister, 0U, word),
        word, words);
}

core::Status pushGuestValue(uint8_t source,
                            const RegisterAssignment& assignment,
                            std::vector<uint32_t>& words) {
    uint32_t word = 0;
    auto status = appendWord(
        AArch64Encoder::subImmediate64(assignment.guestStackRegister,
                                       assignment.guestStackRegister, 8U, word),
        word, words);
    if (!status) return status;
    status = materializeHostAddress(assignment.guestStackRegister, words);
    if (!status) return status;
    return appendWord(
        AArch64Encoder::store64(source,
                                exec::kAArch64AddressScratchRegister, 0U, word),
        word, words);
}

core::Status emitCallReturnPush(const X86Instruction& instruction,
                                const RegisterAssignment& assignment,
                                std::vector<uint32_t>& words) {
    if (instruction.pc > std::numeric_limits<uint64_t>::max() - instruction.length) {
        return invalid("x86 call return address overflows");
    }
    const uint64_t returnPC = instruction.pc + instruction.length;
    auto status = emitMoveImmediate64(exec::kAArch64DynamicTargetRegister,
                                      returnPC, words);
    if (!status) return status;
    return pushGuestValue(exec::kAArch64DynamicTargetRegister, assignment, words);
}

core::Status emitIndirectTarget(const X86Instruction& instruction,
                                const RegisterAssignment& assignment,
                                bool afterCallPush,
                                std::vector<uint32_t>& words) {
    const uint8_t target = exec::kAArch64DynamicTargetRegister;
    if (!instruction.hasMemoryOperand) {
        uint8_t source = 0;
        auto status = hostRegisterFor(assignment, instruction.source, source);
        if (!status) return status;
        status = copyRegister64(target, source, words);
        if (!status) return status;
        if (afterCallPush && instruction.source == X86Register::RSP) {
            uint32_t word = 0;
            status = appendWord(
                AArch64Encoder::addImmediate64(target, target, 8U, word),
                word, words);
        }
        return status;
    }

    X86MemoryAddress memory = instruction.memory;
    if (afterCallPush && memory.base == X86Register::RSP) {
        if (memory.displacement > std::numeric_limits<int64_t>::max() - 8) {
            return invalid("x86 indirect CALL stack-relative address overflows");
        }
        memory.displacement += 8;
    }
    auto status = materializeMemoryHostAddress(memory, instruction, assignment, words);
    if (!status) return status;
    uint32_t word = 0;
    return appendWord(
        AArch64Encoder::load64(target, exec::kAArch64AddressScratchRegister,
                               0U, word),
        word, words);
}

core::Status advanceGuestStack(uint64_t amount,
                               const RegisterAssignment& assignment,
                               std::vector<uint32_t>& words) {
    if (amount == 0) return core::Status::ok();
    uint32_t word = 0;
    if (amount <= 0x0fffU) {
        return appendWord(
            AArch64Encoder::addImmediate64(assignment.guestStackRegister,
                                           assignment.guestStackRegister,
                                           static_cast<uint16_t>(amount), word),
            word, words);
    }
    auto status = emitMoveImmediate64(exec::kAArch64ValueScratchRegister,
                                      amount, words);
    if (!status) return status;
    return appendWord(
        AArch64Encoder::addRegister64(assignment.guestStackRegister,
                                      assignment.guestStackRegister,
                                      exec::kAArch64ValueScratchRegister, word),
        word, words);
}

enum class LocalFlagsProducer : uint8_t {
    None,
    Compare,
    Test,
    Add,
    Subtract,
    Logical,
};

struct ConditionSelection {
    bool constant = false;
    bool value = false;
    uint8_t armCondition = 0;
};

core::Status conditionSelection(X86Condition condition,
                                LocalFlagsProducer producer,
                                ConditionSelection& selection) {
    if (producer == LocalFlagsProducer::None) {
        return unsupported(
            "x86 Jcc requires flags produced inside the same translated block");
    }
    if (condition == X86Condition::Parity ||
        condition == X86Condition::NotParity) {
        return unsupported("x86 parity-flag conditional branches are not implemented");
    }

    ConditionSelection resolved;
    if (producer == LocalFlagsProducer::Compare ||
        producer == LocalFlagsProducer::Subtract) {
        switch (condition) {
            case X86Condition::Overflow: resolved.armCondition = 0x6; break;
            case X86Condition::NotOverflow: resolved.armCondition = 0x7; break;
            case X86Condition::Below: resolved.armCondition = 0x3; break;
            case X86Condition::AboveOrEqual: resolved.armCondition = 0x2; break;
            case X86Condition::Equal: resolved.armCondition = 0x0; break;
            case X86Condition::NotEqual: resolved.armCondition = 0x1; break;
            case X86Condition::BelowOrEqual: resolved.armCondition = 0x9; break;
            case X86Condition::Above: resolved.armCondition = 0x8; break;
            case X86Condition::Sign: resolved.armCondition = 0x4; break;
            case X86Condition::NotSign: resolved.armCondition = 0x5; break;
            case X86Condition::Less: resolved.armCondition = 0xb; break;
            case X86Condition::GreaterOrEqual: resolved.armCondition = 0xa; break;
            case X86Condition::LessOrEqual: resolved.armCondition = 0xd; break;
            case X86Condition::Greater: resolved.armCondition = 0xc; break;
            case X86Condition::Parity:
            case X86Condition::NotParity:
                return unsupported("x86 parity-flag conditional branches are not implemented");
        }
    } else if (producer == LocalFlagsProducer::Add) {
        switch (condition) {
            case X86Condition::Overflow: resolved.armCondition = 0x6; break;
            case X86Condition::NotOverflow: resolved.armCondition = 0x7; break;
            case X86Condition::Below: resolved.armCondition = 0x2; break;
            case X86Condition::AboveOrEqual: resolved.armCondition = 0x3; break;
            case X86Condition::Equal: resolved.armCondition = 0x0; break;
            case X86Condition::NotEqual: resolved.armCondition = 0x1; break;
            case X86Condition::Sign: resolved.armCondition = 0x4; break;
            case X86Condition::NotSign: resolved.armCondition = 0x5; break;
            case X86Condition::Less: resolved.armCondition = 0xb; break;
            case X86Condition::GreaterOrEqual: resolved.armCondition = 0xa; break;
            case X86Condition::LessOrEqual: resolved.armCondition = 0xd; break;
            case X86Condition::Greater: resolved.armCondition = 0xc; break;
            case X86Condition::BelowOrEqual:
            case X86Condition::Above:
                return unsupported(
                    "x86 JA/JBE after ADD requires composite carry/zero lowering");
            case X86Condition::Parity:
            case X86Condition::NotParity:
                return unsupported("x86 parity-flag conditional branches are not implemented");
        }
    } else {
        switch (condition) {
            case X86Condition::Overflow:
            case X86Condition::Below:
                resolved.constant = true;
                resolved.value = false;
                break;
            case X86Condition::NotOverflow:
            case X86Condition::AboveOrEqual:
                resolved.constant = true;
                resolved.value = true;
                break;
            case X86Condition::Equal: resolved.armCondition = 0x0; break;
            case X86Condition::NotEqual: resolved.armCondition = 0x1; break;
            case X86Condition::BelowOrEqual: resolved.armCondition = 0x0; break;
            case X86Condition::Above: resolved.armCondition = 0x1; break;
            case X86Condition::Sign: resolved.armCondition = 0x4; break;
            case X86Condition::NotSign: resolved.armCondition = 0x5; break;
            case X86Condition::Less: resolved.armCondition = 0x4; break;
            case X86Condition::GreaterOrEqual: resolved.armCondition = 0x5; break;
            case X86Condition::LessOrEqual: resolved.armCondition = 0xd; break;
            case X86Condition::Greater: resolved.armCondition = 0xc; break;
            case X86Condition::Parity:
            case X86Condition::NotParity:
                return unsupported("x86 parity-flag conditional branches are not implemented");
        }
    }

    selection = resolved;
    return core::Status::ok();
}

core::Status emitALURegisterOperation(const X86Instruction& instruction,
                                      uint8_t destination,
                                      uint8_t left,
                                      uint8_t right,
                                      std::vector<uint32_t>& words,
                                      LocalFlagsProducer& producer) {
    const bool wide = is64Bit(instruction.width);
    uint32_t word = 0;
    core::Status status;
    switch (instruction.opcode) {
        case X86Opcode::Add:
            status = appendWord(
                wide ? AArch64Encoder::addsRegister64(destination, left, right, word)
                     : AArch64Encoder::addsRegister32(destination, left, right, word),
                word, words);
            producer = LocalFlagsProducer::Add;
            return status;
        case X86Opcode::Subtract:
            status = appendWord(
                wide ? AArch64Encoder::subsRegister64(destination, left, right, word)
                     : AArch64Encoder::subsRegister32(destination, left, right, word),
                word, words);
            producer = LocalFlagsProducer::Subtract;
            return status;
        case X86Opcode::And:
            status = appendWord(
                wide ? AArch64Encoder::andsRegister64(destination, left, right, word)
                     : AArch64Encoder::andsRegister32(destination, left, right, word),
                word, words);
            producer = LocalFlagsProducer::Logical;
            return status;
        case X86Opcode::Or:
            status = appendWord(
                wide ? AArch64Encoder::orr64(destination, left, right, word)
                     : AArch64Encoder::orr32(destination, left, right, word),
                word, words);
            if (!status) return status;
            status = appendWord(
                wide ? AArch64Encoder::andsRegister64(31U, destination, destination, word)
                     : AArch64Encoder::andsRegister32(31U, destination, destination, word),
                word, words);
            producer = LocalFlagsProducer::Logical;
            return status;
        case X86Opcode::Xor:
            status = appendWord(
                wide ? AArch64Encoder::eor64(destination, left, right, word)
                     : AArch64Encoder::eor32(destination, left, right, word),
                word, words);
            if (!status) return status;
            status = appendWord(
                wide ? AArch64Encoder::andsRegister64(31U, destination, destination, word)
                     : AArch64Encoder::andsRegister32(31U, destination, destination, word),
                word, words);
            producer = LocalFlagsProducer::Logical;
            return status;
        default:
            return invalid("x86 ALU lowering received a non-ALU opcode");
    }
}

core::Status emitALUInstruction(const X86Instruction& instruction,
                                const RegisterAssignment& assignment,
                                std::vector<uint32_t>& words,
                                LocalFlagsProducer& producer) {
    const bool memoryDestination = instruction.hasMemoryOperand &&
                                   instruction.memoryIsDestination;
    uint8_t destination = 0;
    uint8_t left = 0;
    uint8_t right = 0;
    auto status = core::Status::ok();

    if (memoryDestination) {
        status = loadMemoryOperand(instruction, assignment,
                                   exec::kAArch64ValueScratchRegister, words);
        if (!status) return status;
        destination = exec::kAArch64ValueScratchRegister;
        left = destination;
    } else {
        status = hostRegisterFor(assignment, instruction.destination, destination);
        if (!status) return status;
        left = destination;
    }

    if (instruction.hasImmediateOperand) {
        status = emitMoveImmediate64(exec::kAArch64DynamicTargetRegister,
                                     normalizedImmediate(instruction.width,
                                                         instruction.immediate), words);
        if (!status) return status;
        right = exec::kAArch64DynamicTargetRegister;
    } else if (instruction.hasMemoryOperand && !memoryDestination) {
        status = loadMemoryOperand(instruction, assignment,
                                   exec::kAArch64ValueScratchRegister, words);
        if (!status) return status;
        right = exec::kAArch64ValueScratchRegister;
    } else {
        status = hostRegisterFor(assignment, instruction.source, right);
        if (!status) return status;
    }

    status = emitALURegisterOperation(instruction, destination, left, right,
                                      words, producer);
    if (!status) return status;
    if (!memoryDestination) return core::Status::ok();
    return storeIntegerValue(instruction.width, destination, words);
}

core::Status emitCompareOperands(const X86Instruction& instruction,
                                 const RegisterAssignment& assignment,
                                 bool logicalTest,
                                 std::vector<uint32_t>& words) {
    uint8_t left = 0;
    uint8_t right = 0;
    auto status = core::Status::ok();

    if (!instruction.hasMemoryOperand) {
        status = hostRegisterFor(assignment, instruction.destination, left);
        if (!status) return status;
        status = hostRegisterFor(assignment, instruction.source, right);
        if (!status) return status;
    } else if (instruction.memoryIsDestination) {
        status = loadMemoryOperand(instruction, assignment,
                                   exec::kAArch64DynamicTargetRegister, words);
        if (!status) return status;
        left = exec::kAArch64DynamicTargetRegister;
        status = hostRegisterFor(assignment, instruction.source, right);
        if (!status) return status;
    } else {
        status = hostRegisterFor(assignment, instruction.destination, left);
        if (!status) return status;
        status = loadMemoryOperand(instruction, assignment,
                                   exec::kAArch64DynamicTargetRegister, words);
        if (!status) return status;
        right = exec::kAArch64DynamicTargetRegister;
    }

    const bool wide = is64Bit(instruction.width);
    uint32_t word = 0;
    return appendWord(
        logicalTest
            ? (wide ? AArch64Encoder::andsRegister64(31U, left, right, word)
                    : AArch64Encoder::andsRegister32(31U, left, right, word))
            : (wide ? AArch64Encoder::subsRegister64(31U, left, right, word)
                    : AArch64Encoder::subsRegister32(31U, left, right, word)),
        word, words);
}

core::Status emitCompareImmediate(const X86Instruction& instruction,
                                  const RegisterAssignment& assignment,
                                  std::vector<uint32_t>& words) {
    uint8_t left = 0;
    auto status = core::Status::ok();
    if (instruction.hasMemoryOperand) {
        status = loadMemoryOperand(instruction, assignment,
                                   exec::kAArch64AddressScratchRegister, words);
        if (!status) return status;
        left = exec::kAArch64AddressScratchRegister;
    } else {
        status = hostRegisterFor(assignment, instruction.destination, left);
        if (!status) return status;
    }

    status = emitMoveImmediate64(exec::kAArch64DynamicTargetRegister,
                                 normalizedImmediate(instruction.width,
                                                     instruction.immediate), words);
    if (!status) return status;
    uint32_t word = 0;
    return appendWord(
        is64Bit(instruction.width)
            ? AArch64Encoder::subsRegister64(31U, left,
                                             exec::kAArch64DynamicTargetRegister, word)
            : AArch64Encoder::subsRegister32(31U, left,
                                             exec::kAArch64DynamicTargetRegister, word),
        word, words);
}

core::Status emitConditionalTarget(const X86Instruction& instruction,
                                   LocalFlagsProducer producer,
                                   std::vector<uint32_t>& words) {
    if (instruction.pc > std::numeric_limits<uint64_t>::max() - instruction.length) {
        return invalid("x86 conditional fallthrough address overflows");
    }
    ConditionSelection selection;
    auto status = conditionSelection(instruction.condition, producer, selection);
    if (!status) return status;

    const uint64_t fallthrough = instruction.pc + instruction.length;
    status = emitMoveImmediate64(exec::kAArch64DynamicTargetRegister,
                                 instruction.target, words);
    if (!status) return status;
    status = emitMoveImmediate64(exec::kAArch64AddressScratchRegister,
                                 fallthrough, words);
    if (!status) return status;

    if (selection.constant) {
        if (!selection.value) {
            return copyRegister64(exec::kAArch64DynamicTargetRegister,
                                  exec::kAArch64AddressScratchRegister, words);
        }
        return core::Status::ok();
    }

    uint32_t word = 0;
    return appendWord(
        AArch64Encoder::csel64(exec::kAArch64DynamicTargetRegister,
                               exec::kAArch64DynamicTargetRegister,
                               exec::kAArch64AddressScratchRegister,
                               selection.armCondition, word),
        word, words);
}

}  // namespace

core::Status TranslationEngine::translateBlock(std::span<const uint8_t> guestBytes,
                                               uint64_t guestPC,
                                               TranslatedBlock& out) const {
    RegisterAssignment assignment;
    auto status = registerAssignmentFor(profile_, assignment);
    if (!status) return status;

    X86DecodedBlock decoded;
    X86_64Decoder decoder;
    status = decoder.decodeBlock(guestBytes, guestPC, 64, decoded);
    if (!status) return status;

    TranslatedBlock block;
    block.guestPC = decoded.guestPC;
    block.guestSize = decoded.guestSize;
    block.exitKind = decoded.exitKind;
    block.exitTarget = decoded.exitTarget;
    block.hostWords.reserve(decoded.instructions.size() * 10U + 1U);

    LocalFlagsProducer localFlags = LocalFlagsProducer::None;
    uint32_t word = 0;
    for (const auto& instruction : decoded.instructions) {
        uint8_t destination = 0;
        uint8_t source = 0;
        switch (instruction.opcode) {
            case X86Opcode::Nop:
                block.hostWords.push_back(AArch64Encoder::nop());
                break;

            case X86Opcode::MoveImmediate:
                if (instruction.hasMemoryOperand) {
                    status = materializeMemoryHostAddress(instruction.memory, instruction,
                                                          assignment, block.hostWords);
                    if (!status) return status;
                    status = emitMoveImmediate64(exec::kAArch64ValueScratchRegister,
                                                 normalizedImmediate(instruction.width,
                                                                     instruction.immediate),
                                                 block.hostWords);
                    if (!status) return status;
                    status = storeIntegerValue(instruction.width,
                                               exec::kAArch64ValueScratchRegister,
                                               block.hostWords);
                    if (!status) return status;
                    break;
                }
                status = hostRegisterFor(assignment, instruction.destination, destination);
                if (!status) return status;
                status = emitMoveImmediate64(destination,
                                             normalizedImmediate(instruction.width,
                                                                 instruction.immediate),
                                             block.hostWords);
                if (!status) return status;
                break;

            case X86Opcode::MoveRegister:
                status = hostRegisterFor(assignment, instruction.destination, destination);
                if (!status) return status;
                status = hostRegisterFor(assignment, instruction.source, source);
                if (!status) return status;
                status = copyIntegerRegister(instruction.width, destination, source,
                                             block.hostWords);
                if (!status) return status;
                break;

            case X86Opcode::MoveLoad:
                status = hostRegisterFor(assignment, instruction.destination, destination);
                if (!status) return status;
                status = loadMemoryOperand(instruction, assignment, destination,
                                           block.hostWords);
                if (!status) return status;
                break;

            case X86Opcode::MoveStore:
                status = hostRegisterFor(assignment, instruction.source, source);
                if (!status) return status;
                status = materializeMemoryHostAddress(instruction.memory, instruction,
                                                      assignment, block.hostWords);
                if (!status) return status;
                status = storeIntegerValue(instruction.width, source, block.hostWords);
                if (!status) return status;
                break;

            case X86Opcode::Lea:
                status = hostRegisterFor(assignment, instruction.destination, destination);
                if (!status) return status;
                status = emitEffectiveGuestAddress(instruction.memory, instruction,
                                                   assignment, block.hostWords);
                if (!status) return status;
                status = copyIntegerRegister(instruction.width, destination,
                                             exec::kAArch64AddressScratchRegister,
                                             block.hostWords);
                if (!status) return status;
                break;

            case X86Opcode::Add:
            case X86Opcode::Subtract:
            case X86Opcode::And:
            case X86Opcode::Or:
            case X86Opcode::Xor:
                status = emitALUInstruction(instruction, assignment,
                                            block.hostWords, localFlags);
                if (!status) return status;
                break;

            case X86Opcode::Compare:
                status = emitCompareOperands(instruction, assignment, false,
                                             block.hostWords);
                if (!status) return status;
                localFlags = LocalFlagsProducer::Compare;
                break;

            case X86Opcode::CompareImmediate:
                status = emitCompareImmediate(instruction, assignment,
                                              block.hostWords);
                if (!status) return status;
                localFlags = LocalFlagsProducer::Compare;
                break;

            case X86Opcode::Test:
                status = emitCompareOperands(instruction, assignment, true,
                                             block.hostWords);
                if (!status) return status;
                localFlags = LocalFlagsProducer::Test;
                break;

            case X86Opcode::PushRegister64:
                status = hostRegisterFor(assignment, instruction.source, source);
                if (!status) return status;
                if (instruction.source == X86Register::RSP) {
                    status = copyRegister64(exec::kAArch64DynamicTargetRegister,
                                            source, block.hostWords);
                    if (!status) return status;
                    source = exec::kAArch64DynamicTargetRegister;
                }
                status = pushGuestValue(source, assignment, block.hostWords);
                if (!status) return status;
                break;

            case X86Opcode::PushImmediate64:
                status = emitMoveImmediate64(exec::kAArch64DynamicTargetRegister,
                                             instruction.immediate, block.hostWords);
                if (!status) return status;
                status = pushGuestValue(exec::kAArch64DynamicTargetRegister,
                                        assignment, block.hostWords);
                if (!status) return status;
                break;

            case X86Opcode::PopRegister64:
                status = hostRegisterFor(assignment, instruction.destination, destination);
                if (!status) return status;
                status = materializeHostAddress(assignment.guestStackRegister,
                                                block.hostWords);
                if (!status) return status;
                if (instruction.destination == X86Register::RSP) {
                    status = appendWord(
                        AArch64Encoder::load64(exec::kAArch64DynamicTargetRegister,
                                               exec::kAArch64AddressScratchRegister,
                                               0U, word),
                        word, block.hostWords);
                    if (!status) return status;
                    status = advanceGuestStack(8U, assignment, block.hostWords);
                    if (!status) return status;
                    status = copyRegister64(assignment.guestStackRegister,
                                            exec::kAArch64DynamicTargetRegister,
                                            block.hostWords);
                    if (!status) return status;
                    break;
                }
                status = appendWord(
                    AArch64Encoder::load64(destination,
                                           exec::kAArch64AddressScratchRegister,
                                           0U, word),
                    word, block.hostWords);
                if (!status) return status;
                status = advanceGuestStack(8U, assignment, block.hostWords);
                if (!status) return status;
                break;

            case X86Opcode::Leave: {
                uint8_t base = 0;
                status = hostRegisterFor(assignment, X86Register::RBP, base);
                if (!status) return status;
                status = copyRegister64(assignment.guestStackRegister, base,
                                        block.hostWords);
                if (!status) return status;
                status = materializeHostAddress(assignment.guestStackRegister,
                                                block.hostWords);
                if (!status) return status;
                status = appendWord(
                    AArch64Encoder::load64(base,
                                           exec::kAArch64AddressScratchRegister,
                                           0U, word),
                    word, block.hostWords);
                if (!status) return status;
                status = advanceGuestStack(8U, assignment, block.hostWords);
                if (!status) return status;
                break;
            }

            case X86Opcode::CallRelative:
                status = emitCallReturnPush(instruction, assignment, block.hostWords);
                if (!status) return status;
                break;

            case X86Opcode::CallIndirect64:
                status = emitCallReturnPush(instruction, assignment, block.hostWords);
                if (!status) return status;
                status = emitIndirectTarget(instruction, assignment, true,
                                            block.hostWords);
                if (!status) return status;
                block.dynamicTargetHostRegister = exec::kAArch64DynamicTargetRegister;
                break;

            case X86Opcode::JumpIndirect64:
                status = emitIndirectTarget(instruction, assignment, false,
                                            block.hostWords);
                if (!status) return status;
                block.dynamicTargetHostRegister = exec::kAArch64DynamicTargetRegister;
                break;

            case X86Opcode::JumpConditional:
                status = emitConditionalTarget(instruction, localFlags,
                                               block.hostWords);
                if (!status) return status;
                block.dynamicTargetHostRegister = exec::kAArch64DynamicTargetRegister;
                break;

            case X86Opcode::Return: {
                status = materializeHostAddress(assignment.guestStackRegister,
                                                block.hostWords);
                if (!status) return status;
                status = appendWord(
                    AArch64Encoder::load64(exec::kAArch64DynamicTargetRegister,
                                           exec::kAArch64AddressScratchRegister,
                                           0U, word),
                    word, block.hostWords);
                if (!status) return status;
                const uint64_t adjustment = 8U +
                    (instruction.hasImmediateOperand ? instruction.immediate : 0U);
                status = advanceGuestStack(adjustment, assignment, block.hostWords);
                if (!status) return status;
                block.dynamicTargetHostRegister = exec::kAArch64DynamicTargetRegister;
                break;
            }

            case X86Opcode::JumpRelative:
            case X86Opcode::Syscall:
                break;
        }
    }

    block.hostWords.push_back(AArch64Encoder::ret());
    out = std::move(block);
    return core::Status::ok();
}

}  // namespace mosaic::dbt
