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

core::Status copyRegister(uint8_t destination, uint8_t source,
                          std::vector<uint32_t>& words) {
    uint32_t word = 0;
    return appendWord(AArch64Encoder::orr64(destination, 31U, source, word),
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
    block.hostWords.reserve(decoded.instructions.size() * 4U + 1U);

    uint32_t word = 0;
    for (const auto& instruction : decoded.instructions) {
        uint8_t destination = 0;
        uint8_t source = 0;
        switch (instruction.opcode) {
            case X86Opcode::Nop:
                block.hostWords.push_back(AArch64Encoder::nop());
                break;

            case X86Opcode::MoveImmediate64:
                status = hostRegisterFor(assignment, instruction.destination, destination);
                if (!status) return status;
                status = emitMoveImmediate64(destination, instruction.immediate,
                                             block.hostWords);
                if (!status) return status;
                break;

            case X86Opcode::MoveRegister64:
                status = hostRegisterFor(assignment, instruction.destination, destination);
                if (!status) return status;
                status = hostRegisterFor(assignment, instruction.source, source);
                if (!status) return status;
                status = copyRegister(destination, source, block.hostWords);
                if (!status) return status;
                break;

            case X86Opcode::LeaRipRelative:
                status = hostRegisterFor(assignment, instruction.destination, destination);
                if (!status) return status;
                // Keep guest pointers in guest virtual-address form. Memory
                // dereferences apply the runtime bias separately.
                status = emitMoveImmediate64(destination, instruction.immediate,
                                             block.hostWords);
                if (!status) return status;
                break;

            case X86Opcode::PushRegister64:
                status = hostRegisterFor(assignment, instruction.source, source);
                if (!status) return status;
                // PUSH RSP stores the pre-decrement guest value. X16 is a
                // translated-execution scratch register, never guest state.
                if (instruction.source == X86Register::RSP) {
                    status = copyRegister(exec::kAArch64DynamicTargetRegister,
                                          source, block.hostWords);
                    if (!status) return status;
                    source = exec::kAArch64DynamicTargetRegister;
                }
                status = appendWord(
                    AArch64Encoder::subImmediate64(assignment.guestStackRegister,
                                                   assignment.guestStackRegister,
                                                   8U, word),
                    word, block.hostWords);
                if (!status) return status;
                status = materializeHostAddress(assignment.guestStackRegister,
                                                block.hostWords);
                if (!status) return status;
                status = appendWord(
                    AArch64Encoder::store64(source,
                                            exec::kAArch64AddressScratchRegister,
                                            0U, word),
                    word, block.hostWords);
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
                    status = appendWord(
                        AArch64Encoder::addImmediate64(assignment.guestStackRegister,
                                                       assignment.guestStackRegister,
                                                       8U, word),
                        word, block.hostWords);
                    if (!status) return status;
                    status = copyRegister(assignment.guestStackRegister,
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
                status = appendWord(
                    AArch64Encoder::addImmediate64(assignment.guestStackRegister,
                                                   assignment.guestStackRegister,
                                                   8U, word),
                    word, block.hostWords);
                if (!status) return status;
                break;

            case X86Opcode::CallRelative: {
                if (instruction.pc > std::numeric_limits<uint64_t>::max() -
                                         instruction.length) {
                    return invalid("x86 call return address overflows");
                }
                const uint64_t returnPC = instruction.pc + instruction.length;
                status = emitMoveImmediate64(exec::kAArch64DynamicTargetRegister,
                                             returnPC, block.hostWords);
                if (!status) return status;
                status = appendWord(
                    AArch64Encoder::subImmediate64(assignment.guestStackRegister,
                                                   assignment.guestStackRegister,
                                                   8U, word),
                    word, block.hostWords);
                if (!status) return status;
                status = materializeHostAddress(assignment.guestStackRegister,
                                                block.hostWords);
                if (!status) return status;
                status = appendWord(
                    AArch64Encoder::store64(exec::kAArch64DynamicTargetRegister,
                                            exec::kAArch64AddressScratchRegister,
                                            0U, word),
                    word, block.hostWords);
                if (!status) return status;
                break;
            }

            case X86Opcode::Return:
                status = materializeHostAddress(assignment.guestStackRegister,
                                                block.hostWords);
                if (!status) return status;
                status = appendWord(
                    AArch64Encoder::load64(exec::kAArch64DynamicTargetRegister,
                                           exec::kAArch64AddressScratchRegister,
                                           0U, word),
                    word, block.hostWords);
                if (!status) return status;
                status = appendWord(
                    AArch64Encoder::addImmediate64(assignment.guestStackRegister,
                                                   assignment.guestStackRegister,
                                                   8U, word),
                    word, block.hostWords);
                if (!status) return status;
                block.dynamicTargetHostRegister = exec::kAArch64DynamicTargetRegister;
                break;

            case X86Opcode::JumpRelative:
            case X86Opcode::Syscall:
                // The runtime dispatcher owns guest control-flow and ABI
                // transitions. Keeping exits explicit avoids host branches
                // accidentally escaping the immutable translated block map.
                break;
        }
    }

    // Every fragment is entered by the shared AArch64 invoker with BLR. Guest
    // RET remains explicit metadata; this host RET only returns to Mosaic.
    block.hostWords.push_back(AArch64Encoder::ret());
    out = std::move(block);
    return core::Status::ok();
}

}  // namespace mosaic::dbt
