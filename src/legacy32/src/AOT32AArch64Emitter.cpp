/*
 * Mosaic — ARM32 IR -> AArch64 AOT block emitter.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 implementation. See docs/legacy32/PROVENANCE.md.
 */
#include <mosaic/legacy32/AOT32AArch64Emitter.h>

#include <array>
#include <cstddef>
#include <limits>
#include <vector>

#include <mosaic/legacy32/AArch64Encoder.h>

namespace mosaic::legacy32 {
namespace {

constexpr uint8_t kInvalidHostRegister = 0xFFU;
constexpr uint8_t kScratchOldFlags = 16U;
constexpr uint8_t kScratchNewFlags = 17U;
constexpr uint8_t kAppleReservedRegister = 18U;
constexpr uint8_t kScratchMask = 21U;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

AOT32Condition inverseCondition(AOT32Condition condition) {
    return static_cast<AOT32Condition>(static_cast<uint8_t>(condition) ^ 1U);
}

core::Status appendWord(core::Status status, uint32_t word, std::vector<uint32_t>& words) {
    if (!status) return status;
    words.push_back(word);
    return core::Status::ok();
}

core::Status appendMoveImmediate(uint8_t destination,
                                 uint32_t immediate,
                                 std::vector<uint32_t>& words) {
    uint32_t word = 0;
    auto status = AArch64Encoder::movz32(destination,
                                         static_cast<uint16_t>(immediate & 0xFFFFU),
                                         0, word);
    if (!(status = appendWord(status, word, words))) return status;

    const uint16_t high = static_cast<uint16_t>(immediate >> 16U);
    if (high != 0) {
        status = AArch64Encoder::movk32(destination, high, 16, word);
        if (!(status = appendWord(status, word, words))) return status;
    }
    return core::Status::ok();
}

core::Status appendNZPreservingCV(uint8_t valueRegister,
                                  std::vector<uint32_t>& words) {
    // Thumb MOVS writes N/Z but preserves the previous C/V values. AArch64 has
    // no direct instruction with exactly that flag behavior, so preserve the
    // old flags, derive N/Z from the translated value, and merge the two sets.
    // Scratch registers are outside the guest register map and are never visible
    // across an AOT32 runtime boundary.
    uint32_t word = 0;
    auto status = AArch64Encoder::readNZCV(kScratchOldFlags, word);
    if (!(status = appendWord(status, word, words))) return status;

    status = AArch64Encoder::subImmediate32(31U, valueRegister, 0, true, word);
    if (!(status = appendWord(status, word, words))) return status;

    status = AArch64Encoder::readNZCV(kScratchNewFlags, word);
    if (!(status = appendWord(status, word, words))) return status;

    status = AArch64Encoder::movz32(kScratchMask, 0x3000U, 16, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::andRegister32(kScratchOldFlags,
                                           kScratchOldFlags,
                                           kScratchMask, word);
    if (!(status = appendWord(status, word, words))) return status;

    status = AArch64Encoder::movz32(kScratchMask, 0xC000U, 16, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::andRegister32(kScratchNewFlags,
                                           kScratchNewFlags,
                                           kScratchMask, word);
    if (!(status = appendWord(status, word, words))) return status;

    status = AArch64Encoder::orrRegister32(kScratchOldFlags,
                                           kScratchOldFlags,
                                           kScratchNewFlags, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::writeNZCV(kScratchOldFlags, word);
    return appendWord(status, word, words);
}

core::Status appendPredicated(AOT32Condition condition,
                              const std::vector<uint32_t>& sequence,
                              std::vector<uint32_t>& words) {
    if (sequence.empty()) return core::Status::ok();
    if (condition == AOT32Condition::Always) {
        words.insert(words.end(), sequence.begin(), sequence.end());
        return core::Status::ok();
    }
    if (static_cast<uint8_t>(condition) >
        static_cast<uint8_t>(AOT32Condition::SignedLessOrEqual)) {
        return invalid("AOT32 instruction has an invalid predicate");
    }
    if (sequence.size() >= static_cast<size_t>(std::numeric_limits<int64_t>::max() / 4)) {
        return invalid("AOT32 predicated instruction sequence is too large");
    }

    uint32_t skip = 0;
    const int64_t skipBytes = static_cast<int64_t>(sequence.size() + 1U) * 4;
    auto status = AArch64Encoder::branchConditional(skipBytes,
                                                     inverseCondition(condition),
                                                     skip);
    if (!status) return status;
    words.push_back(skip);
    words.insert(words.end(), sequence.begin(), sequence.end());
    return core::Status::ok();
}

core::Status resolveRegister(const AOT32RegisterMap& registers,
                             uint8_t guest,
                             uint8_t& host) {
    if (guest == kAOT32InvalidRegister) {
        return invalid("AOT32 instruction is missing a required guest register");
    }
    return registers.resolve(guest, host);
}

core::Status emitDataInstruction(const AOT32IRInstruction& instruction,
                                 const AOT32RegisterMap& registers,
                                 std::vector<uint32_t>& sequence) {
    uint8_t rd = 0;
    uint8_t rn = 0;
    uint8_t rm = 0;
    uint32_t word = 0;
    core::Status status;

    switch (instruction.op) {
        case AOT32IROp::Nop:
        case AOT32IROp::It:
            return core::Status::ok();

        case AOT32IROp::MoveImmediate:
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            if (!(status = appendMoveImmediate(rd, instruction.immediate, sequence))) return status;
            if (instruction.flagsWritten == 0) return core::Status::ok();
            if (instruction.flagsWritten != kAOT32FlagsNZ) {
                return unsupported("AOT32 MOV immediate flag behavior is not implemented");
            }
            return appendNZPreservingCV(rd, sequence);

        case AOT32IROp::CompareImmediate:
            if (instruction.flagsWritten != kAOT32FlagsNZCV) {
                return unsupported("AOT32 CMP must materialize full NZCV");
            }
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            status = AArch64Encoder::subImmediate32(31U, rn,
                                                     static_cast<uint16_t>(instruction.immediate),
                                                     true, word);
            return appendWord(status, word, sequence);

        case AOT32IROp::AddImmediate:
        case AOT32IROp::SubImmediate: {
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (instruction.flagsWritten != 0 && instruction.flagsWritten != kAOT32FlagsNZCV) {
                return unsupported("AOT32 add/sub immediate has unsupported partial flag writes");
            }
            if (instruction.immediate > 0x0FFFU) {
                return unsupported("AOT32 add/sub immediate exceeds current AArch64 imm12 lowering");
            }
            const bool setFlags = instruction.flagsWritten == kAOT32FlagsNZCV;
            status = instruction.op == AOT32IROp::AddImmediate
                         ? AArch64Encoder::addImmediate32(rd, rn,
                                                         static_cast<uint16_t>(instruction.immediate),
                                                         setFlags, word)
                         : AArch64Encoder::subImmediate32(rd, rn,
                                                         static_cast<uint16_t>(instruction.immediate),
                                                         setFlags, word);
            return appendWord(status, word, sequence);
        }

        case AOT32IROp::AddRegister:
        case AOT32IROp::SubRegister: {
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (!(status = resolveRegister(registers, instruction.rm, rm))) return status;
            if (instruction.flagsWritten != 0 && instruction.flagsWritten != kAOT32FlagsNZCV) {
                return unsupported("AOT32 add/sub register has unsupported partial flag writes");
            }
            const bool setFlags = instruction.flagsWritten == kAOT32FlagsNZCV;
            status = instruction.op == AOT32IROp::AddRegister
                         ? AArch64Encoder::addRegister32(rd, rn, rm, setFlags, word)
                         : AArch64Encoder::subRegister32(rd, rn, rm, setFlags, word);
            return appendWord(status, word, sequence);
        }

        case AOT32IROp::BranchDirect:
        case AOT32IROp::CallDirect:
        case AOT32IROp::BranchRegister:
        case AOT32IROp::CallRegister:
        case AOT32IROp::SupervisorCall:
            return invalid("control-flow instruction reached AOT32 data emitter");
    }

    return unsupported("unknown AOT32 IR operation");
}

}  // namespace

AOT32RegisterMap AOT32RegisterMap::mosaicDefault() {
    AOT32RegisterMap map;
    map.guestToHost.fill(kInvalidHostRegister);
    for (uint8_t guest = 0; guest <= 12U; ++guest) {
        map.guestToHost[guest] = static_cast<uint8_t>(guest + 3U);
    }
    map.guestToHost[13] = 19U;  // guest SP kept as an ordinary 32-bit value
    map.guestToHost[14] = 20U;  // guest LR; host x30 remains the AArch64 link register
    map.guestToHost[15] = kInvalidHostRegister;  // guest PC is semantic, never a cached GPR
    return map;
}

core::Status AOT32RegisterMap::validate() const {
    std::array<bool, 31> used{};
    for (uint8_t guest = 0; guest <= 14U; ++guest) {
        const uint8_t host = guestToHost[guest];
        if (host >= 31U) return invalid("AOT32 register map contains an invalid host register");
        if (host <= 2U || host == kScratchOldFlags || host == kScratchNewFlags ||
            host == kAppleReservedRegister || host == kScratchMask) {
            return invalid("AOT32 register map collides with runtime/scratch host registers");
        }
        if (used[host]) return invalid("AOT32 register map aliases two guest registers");
        used[host] = true;
    }
    if (guestToHost[15] != kInvalidHostRegister) {
        return invalid("AOT32 guest PC must not be mapped as a normal host register");
    }
    return core::Status::ok();
}

core::Status AOT32RegisterMap::resolve(uint8_t guestRegister, uint8_t& hostRegister) const {
    if (guestRegister >= guestToHost.size() || guestRegister == 15U) {
        return unsupported("AOT32 guest PC cannot be resolved as a cached host register");
    }
    const uint8_t host = guestToHost[guestRegister];
    if (host >= 31U) return invalid("AOT32 guest register has no valid host mapping");
    hostRegister = host;
    return core::Status::ok();
}

core::Status AOT32AArch64Emitter::emit(const AOT32IRBlock& block,
                                       const AOT32RegisterMap& registers,
                                       AOT32EmittedBlock& out) {
    out = {};
    out.guestPC = block.guestPC;
    out.mode = block.mode;
    out.guestSize = block.guestSize;

    auto status = registers.validate();
    if (!status) return status;
    if (block.instructions.empty() || block.guestSize == 0) {
        return invalid("AOT32 emitter received an empty basic block");
    }

    for (size_t index = 0; index < block.instructions.size(); ++index) {
        const auto& instruction = block.instructions[index];
        if (instruction.terminatesBasicBlock()) {
            if (index + 1U != block.instructions.size()) {
                return invalid("AOT32 basic block contains instructions after its terminal");
            }
            out.hasTerminal = true;
            out.terminal = instruction;
            continue;
        }

        std::vector<uint32_t> sequence;
        sequence.reserve(12);
        status = emitDataInstruction(instruction, registers, sequence);
        if (!status) return status;
        status = appendPredicated(instruction.condition, sequence, out.words);
        if (!status) return status;
    }

    if (!out.hasTerminal) {
        return unsupported("AOT32 emitted block has no control-flow/runtime boundary");
    }
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
