/*
 * Mosaic — ARM32 IR -> AArch64 AOT block emitter.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 implementation. See docs/legacy32/PROVENANCE.md.
 */
#include <AOT32AArch64Emitter.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include <AArch64Encoder.h>
#include <AOT32ExecutionABI.h>

namespace mosaic::legacy32 {
namespace {

constexpr uint8_t kInvalidHostRegister = 0xFFU;
constexpr uint8_t kScratchOldFlags = AOT32ExecutionABI::kScratchOldFlags;
constexpr uint8_t kScratchNewFlags = AOT32ExecutionABI::kScratchNewFlags;
constexpr uint8_t kAppleReservedRegister = AOT32ExecutionABI::kAppleReserved;
constexpr uint8_t kScratchMask = AOT32ExecutionABI::kScratchMask;
constexpr uint8_t kGuestMemoryBase = AOT32ExecutionABI::kGuestMemoryBase;
constexpr uint8_t kGuestAddressScratch = AOT32ExecutionABI::kGuestAddressScratch;
constexpr uint8_t kScratchFP0 = 0U;
constexpr uint8_t kScratchFP1 = 1U;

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

core::Status appendMoveImmediate(uint8_t destination, uint32_t immediate,
                                 std::vector<uint32_t>& words) {
    uint32_t word = 0;
    auto status = AArch64Encoder::movz32(destination,
                                         static_cast<uint16_t>(immediate & 0xFFFFU), 0, word);
    if (!(status = appendWord(status, word, words))) return status;
    const uint16_t high = static_cast<uint16_t>(immediate >> 16U);
    if (high != 0) {
        status = AArch64Encoder::movk32(destination, high, 16, word);
        if (!(status = appendWord(status, word, words))) return status;
    }
    return core::Status::ok();
}

core::Status appendNZPreservingCV(uint8_t valueRegister, std::vector<uint32_t>& words) {
    uint32_t word = 0;
    auto status = AArch64Encoder::readNZCV(kScratchOldFlags, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::subImmediate32(31U, valueRegister, 0, true, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::readNZCV(kScratchNewFlags, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::movz32(kScratchMask, 0x3000U, 16, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::andRegister32(kScratchOldFlags, kScratchOldFlags, kScratchMask, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::movz32(kScratchMask, 0xC000U, 16, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::andRegister32(kScratchNewFlags, kScratchNewFlags, kScratchMask, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::orrRegister32(kScratchOldFlags, kScratchOldFlags, kScratchNewFlags, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::writeNZCV(kScratchOldFlags, word);
    return appendWord(status, word, words);
}

core::Status appendNZWithCarryPreservingV(uint8_t valueRegister,
                                              AOT32CarryPolicy carryPolicy,
                                              std::vector<uint32_t>& words) {
    uint32_t word = 0;
    auto status = AArch64Encoder::readNZCV(kScratchOldFlags, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::subImmediate32(31U, valueRegister, 0U, true, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::readNZCV(kScratchNewFlags, word);
    if (!(status = appendWord(status, word, words))) return status;

    // Preserve V unconditionally. Preserve C only when ThumbExpandImm says the
    // logical immediate leaves carry unchanged; otherwise inject architectural C.
    const uint16_t oldMask = carryPolicy == AOT32CarryPolicy::Preserve
        ? uint16_t{0x3000U} : uint16_t{0x1000U};
    status = AArch64Encoder::movz32(kScratchMask, oldMask, 16U, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::andRegister32(kScratchOldFlags, kScratchOldFlags,
                                           kScratchMask, word);
    if (!(status = appendWord(status, word, words))) return status;

    status = AArch64Encoder::movz32(kScratchMask, 0xC000U, 16U, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::andRegister32(kScratchNewFlags, kScratchNewFlags,
                                           kScratchMask, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::orrRegister32(kScratchOldFlags, kScratchOldFlags,
                                           kScratchNewFlags, word);
    if (!(status = appendWord(status, word, words))) return status;

    if (carryPolicy == AOT32CarryPolicy::Set) {
        status = AArch64Encoder::movz32(kScratchMask, 0x2000U, 16U, word);
        if (!(status = appendWord(status, word, words))) return status;
        status = AArch64Encoder::orrRegister32(kScratchOldFlags, kScratchOldFlags,
                                               kScratchMask, word);
        if (!(status = appendWord(status, word, words))) return status;
    }
    status = AArch64Encoder::writeNZCV(kScratchOldFlags, word);
    return appendWord(status, word, words);
}

core::Status appendShiftWithNZCPreservingV(uint8_t destination, uint8_t source,
                                                AOT32ShiftType type, uint8_t amount,
                                                std::vector<uint32_t>& words) {
    if (type != AOT32ShiftType::Lsl && type != AOT32ShiftType::Lsr &&
        type != AOT32ShiftType::Asr) {
        return unsupported("AOT32 flag-setting shift type is not implemented");
    }
    if (amount == 0U || amount > 32U || (type == AOT32ShiftType::Lsl && amount > 31U)) {
        return invalid("AOT32 flag-setting shift amount is invalid");
    }

    uint32_t word = 0U;
    auto status = AArch64Encoder::readNZCV(kScratchOldFlags, word);
    if (!(status = appendWord(status, word, words))) return status;

    // ARM carry-out is the last source bit shifted out. Compute it before a
    // potentially in-place destination write, normalize it to bit 0 and then
    // position it at NZCV.C (bit 29).
    if (type == AOT32ShiftType::Lsl) {
        status = AArch64Encoder::lsrImmediate32(kScratchMask, source,
                                                static_cast<uint8_t>(32U - amount), word);
        if (!(status = appendWord(status, word, words))) return status;
    } else {
        const uint8_t carryShift = amount == 32U ? 31U : static_cast<uint8_t>(amount - 1U);
        if (carryShift == 0U) {
            status = AArch64Encoder::orrRegister32(kScratchMask, 31U, source, word);
        } else {
            status = AArch64Encoder::lsrImmediate32(kScratchMask, source, carryShift, word);
        }
        if (!(status = appendWord(status, word, words))) return status;
    }
    status = AArch64Encoder::movz32(kGuestAddressScratch, 1U, 0U, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::andRegister32(kScratchMask, kScratchMask,
                                           kGuestAddressScratch, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::lslImmediate32(kScratchMask, kScratchMask, 29U, word);
    if (!(status = appendWord(status, word, words))) return status;

    if (type == AOT32ShiftType::Lsl) {
        status = AArch64Encoder::lslImmediate32(destination, source, amount, word);
    } else if (type == AOT32ShiftType::Lsr) {
        status = amount == 32U
            ? AArch64Encoder::movz32(destination, 0U, 0U, word)
            : AArch64Encoder::lsrImmediate32(destination, source, amount, word);
    } else {
        status = AArch64Encoder::asrImmediate32(destination, source,
                                                amount == 32U ? 31U : amount, word);
    }
    if (!(status = appendWord(status, word, words))) return status;

    // Derive N/Z from the result. SUBS #0 gives the correct N/Z but synthetic
    // C/V, so merge only N/Z with the old V and the architectural shift carry.
    status = AArch64Encoder::subImmediate32(31U, destination, 0U, true, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::readNZCV(kScratchNewFlags, word);
    if (!(status = appendWord(status, word, words))) return status;

    status = AArch64Encoder::movz32(kGuestAddressScratch, 0x1000U, 16U, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::andRegister32(kScratchOldFlags, kScratchOldFlags,
                                           kGuestAddressScratch, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::movz32(kGuestAddressScratch, 0xC000U, 16U, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::andRegister32(kScratchNewFlags, kScratchNewFlags,
                                           kGuestAddressScratch, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::orrRegister32(kScratchOldFlags, kScratchOldFlags,
                                           kScratchNewFlags, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::orrRegister32(kScratchOldFlags, kScratchOldFlags,
                                           kScratchMask, word);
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
    if (static_cast<uint8_t>(condition) > static_cast<uint8_t>(AOT32Condition::SignedLessOrEqual)) {
        return invalid("AOT32 instruction has an invalid predicate");
    }
    if (sequence.size() >= static_cast<size_t>(std::numeric_limits<int64_t>::max() / 4)) {
        return invalid("AOT32 predicated instruction sequence is too large");
    }
    uint32_t skip = 0;
    const int64_t skipBytes = static_cast<int64_t>(sequence.size() + 1U) * 4;
    auto status = AArch64Encoder::branchConditional(skipBytes, inverseCondition(condition), skip);
    if (!status) return status;
    words.push_back(skip);
    words.insert(words.end(), sequence.begin(), sequence.end());
    return core::Status::ok();
}

core::Status resolveRegister(const AOT32RegisterMap& registers, uint8_t guest, uint8_t& host) {
    if (guest == kAOT32InvalidRegister) return invalid("AOT32 instruction is missing a required guest register");
    return registers.resolve(guest, host);
}

core::Status appendArenaAddressFromGuestVA(uint8_t guestVARegister,
                                           std::vector<uint32_t>& words) {
    uint32_t word = 0;
    auto status = AArch64Encoder::addRegister64(kGuestAddressScratch, kGuestMemoryBase,
                                                 guestVARegister, word);
    return appendWord(status, word, words);
}

core::Status appendGuestPointer(uint8_t guestBaseHostRegister, int32_t guestOffset,
                                std::vector<uint32_t>& words) {
    uint32_t word = 0;
    core::Status status;
    if (guestOffset >= 0) {
        if (guestOffset > 0x0FFF) return unsupported("AOT32 guest memory offset exceeds current immediate lowering");
        status = AArch64Encoder::addImmediate32(kGuestAddressScratch, guestBaseHostRegister,
                                                 static_cast<uint16_t>(guestOffset), false, word);
    } else {
        const int64_t magnitude = -static_cast<int64_t>(guestOffset);
        if (magnitude > 0x0FFF) return unsupported("AOT32 negative guest memory offset exceeds current immediate lowering");
        status = AArch64Encoder::subImmediate32(kGuestAddressScratch, guestBaseHostRegister,
                                                 static_cast<uint16_t>(magnitude), false, word);
    }
    if (!(status = appendWord(status, word, words))) return status;
    return appendArenaAddressFromGuestVA(kGuestAddressScratch, words);
}

core::Status appendGuestPointerRegister(uint8_t guestBaseHostRegister,
                                        uint8_t guestOffsetHostRegister,
                                        std::vector<uint32_t>& words) {
    uint32_t word = 0;
    auto status = AArch64Encoder::addRegister32(kGuestAddressScratch,
                                                 guestBaseHostRegister,
                                                 guestOffsetHostRegister,
                                                 false, word);
    if (!(status = appendWord(status, word, words))) return status;
    return appendArenaAddressFromGuestVA(kGuestAddressScratch, words);
}

core::Status appendAbsoluteGuestPointer(uint32_t guestAddress, std::vector<uint32_t>& words) {
    auto status = appendMoveImmediate(kGuestAddressScratch, guestAddress, words);
    if (!status) return status;
    return appendArenaAddressFromGuestVA(kGuestAddressScratch, words);
}

core::Status appendNativeTransfer(AOT32IROp op, uint8_t valueRegister,
                                  std::vector<uint32_t>& words) {
    uint32_t word = 0;
    core::Status status;
    switch (op) {
        case AOT32IROp::LoadWord:
            status = AArch64Encoder::loadUnsignedImmediate32(valueRegister, kGuestAddressScratch, 0, word); break;
        case AOT32IROp::StoreWord:
            status = AArch64Encoder::storeUnsignedImmediate32(valueRegister, kGuestAddressScratch, 0, word); break;
        case AOT32IROp::LoadByte:
            status = AArch64Encoder::loadUnsignedImmediate8(valueRegister, kGuestAddressScratch, 0, word); break;
        case AOT32IROp::LoadSignedByte:
            status = AArch64Encoder::loadUnsignedImmediate8(valueRegister, kGuestAddressScratch, 0, word);
            if (!(status = appendWord(status, word, words))) return status;
            status = AArch64Encoder::lslImmediate32(valueRegister, valueRegister, 24U, word);
            if (!(status = appendWord(status, word, words))) return status;
            status = AArch64Encoder::asrImmediate32(valueRegister, valueRegister, 24U, word);
            return appendWord(status, word, words);
        case AOT32IROp::StoreByte:
            status = AArch64Encoder::storeUnsignedImmediate8(valueRegister, kGuestAddressScratch, 0, word); break;
        case AOT32IROp::LoadHalfword:
            status = AArch64Encoder::loadUnsignedImmediate16(valueRegister, kGuestAddressScratch, 0, word); break;
        case AOT32IROp::LoadSignedHalfword:
            status = AArch64Encoder::loadUnsignedImmediate16(valueRegister, kGuestAddressScratch, 0, word);
            if (!(status = appendWord(status, word, words))) return status;
            status = AArch64Encoder::lslImmediate32(valueRegister, valueRegister, 16U, word);
            if (!(status = appendWord(status, word, words))) return status;
            status = AArch64Encoder::asrImmediate32(valueRegister, valueRegister, 16U, word);
            return appendWord(status, word, words);
        case AOT32IROp::StoreHalfword:
            status = AArch64Encoder::storeUnsignedImmediate16(valueRegister, kGuestAddressScratch, 0, word); break;
        default: return invalid("non-memory operation reached AOT32 memory lowering");
    }
    return appendWord(status, word, words);
}

core::Status appendMemoryTransfer(AOT32IROp op, uint8_t valueRegister, uint8_t baseRegister,
                                  int32_t guestOffset, std::vector<uint32_t>& words) {
    auto status = appendGuestPointer(baseRegister, guestOffset, words);
    if (!status) return status;
    return appendNativeTransfer(op, valueRegister, words);
}

core::Status appendMemoryTransferRegister(AOT32IROp op, uint8_t valueRegister,
                                          uint8_t baseRegister, uint8_t offsetRegister,
                                          std::vector<uint32_t>& words) {
    auto status = appendGuestPointerRegister(baseRegister, offsetRegister, words);
    if (!status) return status;
    return appendNativeTransfer(op, valueRegister, words);
}

core::Status appendStateLoad64(uint8_t targetRegister, uint16_t stateOffset,
                                   std::vector<uint32_t>& words) {
    uint32_t word = 0;
    auto status = AArch64Encoder::addImmediate64(
        kGuestAddressScratch, AOT32ExecutionABI::kStatePointer, stateOffset, false, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::loadUnsignedImmediate64(
        targetRegister, kGuestAddressScratch, 0U, word);
    return appendWord(status, word, words);
}

core::Status appendStateStore64(uint8_t sourceRegister, uint16_t stateOffset,
                                std::vector<uint32_t>& words) {
    uint32_t word = 0;
    auto status = AArch64Encoder::addImmediate64(
        kGuestAddressScratch, AOT32ExecutionABI::kStatePointer, stateOffset, false, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::storeUnsignedImmediate64(
        sourceRegister, kGuestAddressScratch, 0U, word);
    return appendWord(status, word, words);
}

core::Status appendShiftedOperand(const AOT32IRInstruction& instruction,
                                  const AOT32RegisterMap& registers,
                                  uint8_t& operandRegister,
                                  std::vector<uint32_t>& words) {
    auto status = resolveRegister(registers, instruction.rm, operandRegister);
    if (!status) return status;
    if (instruction.shiftType == AOT32ShiftType::None) return core::Status::ok();

    const uint8_t source = operandRegister;
    const uint8_t amount = instruction.shiftAmount;
    if (instruction.shiftType == AOT32ShiftType::Lsr && amount == 32U) {
        status = appendMoveImmediate(kGuestAddressScratch, 0U, words);
    } else if (instruction.shiftType == AOT32ShiftType::Asr && amount == 32U) {
        uint32_t word = 0;
        status = AArch64Encoder::asrImmediate32(kGuestAddressScratch, source, 31U, word);
        if (status) status = appendWord(status, word, words);
    } else {
        uint32_t word = 0;
        switch (instruction.shiftType) {
            case AOT32ShiftType::Lsl:
                status = AArch64Encoder::lslImmediate32(kGuestAddressScratch, source, amount, word); break;
            case AOT32ShiftType::Lsr:
                status = AArch64Encoder::lsrImmediate32(kGuestAddressScratch, source, amount, word); break;
            case AOT32ShiftType::Asr:
                status = AArch64Encoder::asrImmediate32(kGuestAddressScratch, source, amount, word); break;
            case AOT32ShiftType::Ror:
                status = AArch64Encoder::rorImmediate32(kGuestAddressScratch, source, amount, word); break;
            case AOT32ShiftType::None:
                return core::Status::ok();
        }
        if (status) status = appendWord(status, word, words);
    }
    if (!status) return status;
    operandRegister = kGuestAddressScratch;
    return core::Status::ok();
}

core::Status appendAddSignedImmediate(uint8_t rd, uint8_t rn, int32_t value,
                                      std::vector<uint32_t>& words) {
    const uint32_t magnitude = value < 0
        ? static_cast<uint32_t>(-(static_cast<int64_t>(value)))
        : static_cast<uint32_t>(value);
    uint32_t word = 0;
    core::Status status;
    if (magnitude <= 0x0FFFU) {
        status = value < 0
            ? AArch64Encoder::subImmediate32(rd, rn, static_cast<uint16_t>(magnitude), false, word)
            : AArch64Encoder::addImmediate32(rd, rn, static_cast<uint16_t>(magnitude), false, word);
        return appendWord(status, word, words);
    }
    if (!(status = appendMoveImmediate(kGuestAddressScratch, magnitude, words))) return status;
    status = value < 0
        ? AArch64Encoder::subRegister32(rd, rn, kGuestAddressScratch, false, word)
        : AArch64Encoder::addRegister32(rd, rn, kGuestAddressScratch, false, word);
    return appendWord(status, word, words);
}

core::Status appendLiteralWordLoad(uint8_t destination, uint32_t guestAddress,
                                   std::vector<uint32_t>& words) {
    auto status = appendAbsoluteGuestPointer(guestAddress, words);
    if (!status) return status;
    uint32_t word = 0;
    status = AArch64Encoder::loadUnsignedImmediate32(destination, kGuestAddressScratch, 0, word);
    return appendWord(status, word, words);
}

uint8_t registerCount(uint16_t mask) {
    uint8_t count = 0;
    for (uint8_t reg = 0; reg < 16U; ++reg) {
        if ((mask & (static_cast<uint16_t>(1U) << reg)) != 0) ++count;
    }
    return count;
}

core::Status appendPushRegisters(uint16_t mask, const AOT32RegisterMap& registers,
                                 std::vector<uint32_t>& words) {
    if (mask == 0 || (mask & (1U << 15U)) != 0 || (mask & (1U << 13U)) != 0) {
        return unsupported("AOT32 PUSH register mask is unsupported");
    }
    const uint16_t byteCount = static_cast<uint16_t>(registerCount(mask) * 4U);
    uint32_t word = 0;
    auto status = AArch64Encoder::subImmediate32(AOT32ExecutionABI::kGuestSP,
                                                  AOT32ExecutionABI::kGuestSP,
                                                  byteCount, false, word);
    if (!(status = appendWord(status, word, words))) return status;
    uint16_t offset = 0;
    for (uint8_t guest = 0; guest <= 14U; ++guest) {
        if ((mask & (static_cast<uint16_t>(1U) << guest)) == 0) continue;
        uint8_t host = 0;
        if (!(status = resolveRegister(registers, guest, host))) return status;
        if (!(status = appendMemoryTransfer(AOT32IROp::StoreWord, host,
                                             AOT32ExecutionABI::kGuestSP, offset, words))) return status;
        offset = static_cast<uint16_t>(offset + 4U);
    }
    return core::Status::ok();
}

core::Status appendPopRegisters(uint16_t mask, const AOT32RegisterMap& registers,
                                bool includePC, std::vector<uint32_t>& words) {
    const uint16_t allowedMask = includePC ? 0xDFFFU : 0x5FFFU;
    if (mask == 0 || (mask & (1U << 13U)) != 0 ||
        (includePC ? (mask & (1U << 15U)) == 0 : (mask & (1U << 15U)) != 0) ||
        (mask & ~allowedMask) != 0) return unsupported("AOT32 POP register mask is unsupported");
    uint16_t offset = 0;
    core::Status status;
    for (uint8_t guest = 0; guest <= 14U; ++guest) {
        if ((mask & (static_cast<uint16_t>(1U) << guest)) == 0) continue;
        uint8_t host = 0;
        if (!(status = resolveRegister(registers, guest, host))) return status;
        if (!(status = appendMemoryTransfer(AOT32IROp::LoadWord, host,
                                             AOT32ExecutionABI::kGuestSP, offset, words))) return status;
        offset = static_cast<uint16_t>(offset + 4U);
    }
    if (includePC) {
        if (!(status = appendMemoryTransfer(AOT32IROp::LoadWord, kGuestAddressScratch,
                                             AOT32ExecutionABI::kGuestSP, offset, words))) return status;
        offset = static_cast<uint16_t>(offset + 4U);
    }
    uint32_t word = 0;
    status = AArch64Encoder::addImmediate32(AOT32ExecutionABI::kGuestSP,
                                             AOT32ExecutionABI::kGuestSP,
                                             offset, false, word);
    return appendWord(status, word, words);
}

core::Status emitDataInstruction(const AOT32IRInstruction& instruction,
                                 const AOT32RegisterMap& registers,
                                 std::vector<uint32_t>& sequence) {
    uint8_t rd = 0, rn = 0, rm = 0;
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
            if (instruction.flagsWritten != kAOT32FlagsNZ) return unsupported("AOT32 MOV immediate flag behavior is not implemented");
            return appendNZPreservingCV(rd, sequence);

        case AOT32IROp::MoveTopImmediate:
            if (instruction.flagsWritten != 0) return unsupported("AOT32 MOVT cannot write flags");
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            status = AArch64Encoder::movk32(rd, static_cast<uint16_t>(instruction.immediate), 16U, word);
            return appendWord(status, word, sequence);

        case AOT32IROp::MoveRegister:
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            if (instruction.flagsWritten == kAOT32FlagsNZC) {
                if (!(status = resolveRegister(registers, instruction.rm, rm))) return status;
                return appendShiftWithNZCPreservingV(
                    rd, rm, instruction.shiftType, instruction.shiftAmount, sequence);
            }
            if (!(status = appendShiftedOperand(instruction, registers, rm, sequence))) return status;
            status = AArch64Encoder::orrRegister32(rd, 31U, rm, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            if (instruction.flagsWritten == 0U) return core::Status::ok();
            if (instruction.flagsWritten == kAOT32FlagsNZ)
                return appendNZPreservingCV(rd, sequence);
            return unsupported("AOT32 MOV register flag behavior is not implemented");

        case AOT32IROp::SignExtendByte:
        case AOT32IROp::SignExtendHalfword:
        case AOT32IROp::ZeroExtendByte:
        case AOT32IROp::ZeroExtendHalfword: {
            if (instruction.flagsWritten != 0)
                return unsupported("AOT32 extend operation cannot write flags");
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            if (!(status = resolveRegister(registers, instruction.rm, rm))) return status;
            const bool byte = instruction.op == AOT32IROp::SignExtendByte ||
                              instruction.op == AOT32IROp::ZeroExtendByte;
            const bool sign = instruction.op == AOT32IROp::SignExtendByte ||
                              instruction.op == AOT32IROp::SignExtendHalfword;
            const uint8_t shift = byte ? 24U : 16U;
            status = AArch64Encoder::lslImmediate32(rd, rm, shift, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            status = sign ? AArch64Encoder::asrImmediate32(rd, rd, shift, word)
                          : AArch64Encoder::lsrImmediate32(rd, rd, shift, word);
            return appendWord(status, word, sequence);
        }

        case AOT32IROp::ReverseBytes:
        case AOT32IROp::ReverseBytesHalfwords:
        case AOT32IROp::ReverseSignedHalfword: {
            if (instruction.flagsWritten != 0)
                return unsupported("AOT32 reverse operation cannot write flags");
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            if (!(status = resolveRegister(registers, instruction.rm, rm))) return status;
            if (instruction.op == AOT32IROp::ReverseBytes) {
                status = AArch64Encoder::reverseBytes32(rd, rm, word);
                return appendWord(status, word, sequence);
            }
            status = AArch64Encoder::reverseBytesHalfwords32(rd, rm, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            if (instruction.op == AOT32IROp::ReverseBytesHalfwords)
                return core::Status::ok();
            status = AArch64Encoder::lslImmediate32(rd, rd, 16U, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            status = AArch64Encoder::asrImmediate32(rd, rd, 16U, word);
            return appendWord(status, word, sequence);
        }

        case AOT32IROp::MoveCoreToSingle: {
            if (instruction.rd >= 64U) return invalid("AOT32 VFP S register is out of range");
            if (!(status = resolveRegister(registers, instruction.rm, rm))) return status;
            const uint16_t offset = static_cast<uint16_t>(
                offsetof(Arm32State, ext) + instruction.rd * sizeof(uint32_t));
            status = AArch64Encoder::storeUnsignedImmediate32(
                rm, AOT32ExecutionABI::kStatePointer, offset, word);
            return appendWord(status, word, sequence);
        }

        case AOT32IROp::MoveSingleToCore: {
            if (instruction.rm >= 64U) return invalid("AOT32 VFP S register is out of range");
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            const uint16_t offset = static_cast<uint16_t>(
                offsetof(Arm32State, ext) + instruction.rm * sizeof(uint32_t));
            status = AArch64Encoder::loadUnsignedImmediate32(
                rd, AOT32ExecutionABI::kStatePointer, offset, word);
            return appendWord(status, word, sequence);
        }

        case AOT32IROp::MoveCorePairToDouble: {
            if (instruction.rd >= 32U) return invalid("AOT32 VFP D register is out of range");
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (!(status = resolveRegister(registers, instruction.rm, rm))) return status;
            const uint16_t lowOffset = static_cast<uint16_t>(
                offsetof(Arm32State, ext) + instruction.rd * 2U * sizeof(uint32_t));
            status = AArch64Encoder::storeUnsignedImmediate32(
                rn, AOT32ExecutionABI::kStatePointer, lowOffset, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            status = AArch64Encoder::storeUnsignedImmediate32(
                rm, AOT32ExecutionABI::kStatePointer,
                static_cast<uint16_t>(lowOffset + sizeof(uint32_t)), word);
            return appendWord(status, word, sequence);
        }

        case AOT32IROp::MoveDoubleToCore: {
            if (instruction.rm >= 32U) return invalid("AOT32 VFP D register is out of range");
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            const uint16_t lowOffset = static_cast<uint16_t>(
                offsetof(Arm32State, ext) + instruction.rm * 2U * sizeof(uint32_t));
            status = AArch64Encoder::loadUnsignedImmediate32(
                rd, AOT32ExecutionABI::kStatePointer, lowOffset, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            status = AArch64Encoder::loadUnsignedImmediate32(
                rn, AOT32ExecutionABI::kStatePointer,
                static_cast<uint16_t>(lowOffset + sizeof(uint32_t)), word);
            return appendWord(status, word, sequence);
        }

        case AOT32IROp::ConvertSingleToDouble: {
            if (instruction.rd >= 32U || instruction.rm >= 64U)
                return invalid("AOT32 VCVT F64,F32 register is out of range");
            const uint16_t sourceOffset = static_cast<uint16_t>(
                offsetof(Arm32State, ext) + instruction.rm * sizeof(uint32_t));
            const uint16_t destinationOffset = static_cast<uint16_t>(
                offsetof(Arm32State, ext) + instruction.rd * 2U * sizeof(uint32_t));
            status = AArch64Encoder::loadUnsignedImmediate32(
                kScratchMask, AOT32ExecutionABI::kStatePointer, sourceOffset, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            status = AArch64Encoder::fmovSingleFromW(kScratchFP0, kScratchMask, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            status = AArch64Encoder::convertDoubleFromSingle(kScratchFP0, kScratchFP0, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            status = AArch64Encoder::fmovXFromDouble(kScratchMask, kScratchFP0, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            return appendStateStore64(kScratchMask, destinationOffset, sequence);
        }

        case AOT32IROp::MoveDoubleImmediate: {
            if (instruction.rd >= 32U)
                return invalid("AOT32 VMOV F64 immediate destination is out of range");
            const uint16_t destinationOffset = static_cast<uint16_t>(
                offsetof(Arm32State, ext) + instruction.rd * 2U * sizeof(uint32_t));
            const uint32_t low = static_cast<uint32_t>(instruction.immediate64);
            const uint32_t high = static_cast<uint32_t>(instruction.immediate64 >> 32U);
            if (!(status = appendMoveImmediate(kScratchMask, low, sequence))) return status;
            status = AArch64Encoder::storeUnsignedImmediate32(
                kScratchMask, AOT32ExecutionABI::kStatePointer, destinationOffset, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            if (!(status = appendMoveImmediate(kScratchMask, high, sequence))) return status;
            status = AArch64Encoder::storeUnsignedImmediate32(
                kScratchMask, AOT32ExecutionABI::kStatePointer,
                static_cast<uint16_t>(destinationOffset + sizeof(uint32_t)), word);
            return appendWord(status, word, sequence);
        }

        case AOT32IROp::FillDRegisters: {
            const uint8_t count = static_cast<uint8_t>(instruction.immediate);
            if (count == 0U || instruction.rd >= 32U ||
                static_cast<uint16_t>(instruction.rd) + count > 32U)
                return invalid("AOT32 D-register fill range is invalid");
            const uint32_t low = static_cast<uint32_t>(instruction.immediate64);
            const uint32_t high = static_cast<uint32_t>(instruction.immediate64 >> 32U);
            for (uint8_t index = 0U; index < count; ++index) {
                const uint16_t destinationOffset = static_cast<uint16_t>(
                    offsetof(Arm32State, ext) +
                    (instruction.rd + index) * 2U * sizeof(uint32_t));
                if (!(status = appendMoveImmediate(kScratchMask, low, sequence))) return status;
                status = AArch64Encoder::storeUnsignedImmediate32(
                    kScratchMask, AOT32ExecutionABI::kStatePointer, destinationOffset, word);
                if (!(status = appendWord(status, word, sequence))) return status;
                if (!(status = appendMoveImmediate(kScratchMask, high, sequence))) return status;
                status = AArch64Encoder::storeUnsignedImmediate32(
                    kScratchMask, AOT32ExecutionABI::kStatePointer,
                    static_cast<uint16_t>(destinationOffset + sizeof(uint32_t)), word);
                if (!(status = appendWord(status, word, sequence))) return status;
            }
            return core::Status::ok();
        }

        case AOT32IROp::MultiplyDouble: {
            if (instruction.rd >= 32U || instruction.rn >= 32U || instruction.rm >= 32U)
                return invalid("AOT32 VMUL F64 register is out of range");
            const uint16_t leftOffset = static_cast<uint16_t>(
                offsetof(Arm32State, ext) + instruction.rn * 2U * sizeof(uint32_t));
            const uint16_t rightOffset = static_cast<uint16_t>(
                offsetof(Arm32State, ext) + instruction.rm * 2U * sizeof(uint32_t));
            const uint16_t destinationOffset = static_cast<uint16_t>(
                offsetof(Arm32State, ext) + instruction.rd * 2U * sizeof(uint32_t));
            if (!(status = appendStateLoad64(kScratchMask, leftOffset, sequence))) return status;
            status = AArch64Encoder::fmovDoubleFromX(kScratchFP0, kScratchMask, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            if (!(status = appendStateLoad64(kScratchMask, rightOffset, sequence))) return status;
            status = AArch64Encoder::fmovDoubleFromX(kScratchFP1, kScratchMask, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            status = AArch64Encoder::multiplyDouble(kScratchFP0, kScratchFP0, kScratchFP1, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            status = AArch64Encoder::fmovXFromDouble(kScratchMask, kScratchFP0, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            return appendStateStore64(kScratchMask, destinationOffset, sequence);
        }

        case AOT32IROp::ConvertDoubleToSigned32: {
            if (instruction.rd >= 64U || instruction.rm >= 32U)
                return invalid("AOT32 VCVT S32,F64 register is out of range");
            const uint16_t sourceOffset = static_cast<uint16_t>(
                offsetof(Arm32State, ext) + instruction.rm * 2U * sizeof(uint32_t));
            const uint16_t destinationOffset = static_cast<uint16_t>(
                offsetof(Arm32State, ext) + instruction.rd * sizeof(uint32_t));
            if (!(status = appendStateLoad64(kScratchMask, sourceOffset, sequence))) return status;
            status = AArch64Encoder::fmovDoubleFromX(kScratchFP0, kScratchMask, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            status = AArch64Encoder::convertSigned32FromDouble(kScratchMask, kScratchFP0, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            status = AArch64Encoder::storeUnsignedImmediate32(
                kScratchMask, AOT32ExecutionABI::kStatePointer, destinationOffset, word);
            return appendWord(status, word, sequence);
        }

        case AOT32IROp::LoadSingle:
        case AOT32IROp::StoreSingle: {
            if (instruction.rd >= 64U) return invalid("AOT32 VFP S register is out of range");
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            const uint16_t stateOffset = static_cast<uint16_t>(
                offsetof(Arm32State, ext) + instruction.rd * sizeof(uint32_t));
            if (instruction.op == AOT32IROp::LoadSingle) {
                if (!(status = appendMemoryTransfer(AOT32IROp::LoadWord,
                                                     AOT32ExecutionABI::kScratchMask, rn,
                                                     instruction.signedImmediate(), sequence))) {
                    return status;
                }
                status = AArch64Encoder::storeUnsignedImmediate32(
                    AOT32ExecutionABI::kScratchMask, AOT32ExecutionABI::kStatePointer,
                    stateOffset, word);
                return appendWord(status, word, sequence);
            }
            status = AArch64Encoder::loadUnsignedImmediate32(
                AOT32ExecutionABI::kScratchMask, AOT32ExecutionABI::kStatePointer,
                stateOffset, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            return appendMemoryTransfer(AOT32IROp::StoreWord,
                                        AOT32ExecutionABI::kScratchMask, rn,
                                        instruction.signedImmediate(), sequence);
        }

        case AOT32IROp::PushDRegisters:
        case AOT32IROp::PopDRegisters: {
            const uint8_t count = static_cast<uint8_t>(instruction.immediate);
            if (count == 0U || count > 16U || instruction.rd >= 32U ||
                static_cast<uint16_t>(instruction.rd) + count > 32U) {
                return invalid("AOT32 VFP push/pop D-register list is invalid");
            }
            if (!(status = resolveRegister(registers, 13U, rn))) return status;
            const uint16_t byteCount = static_cast<uint16_t>(count * 8U);
            const bool pop = instruction.op == AOT32IROp::PopDRegisters;
            if (!pop) {
                status = AArch64Encoder::subImmediate32(rn, rn, byteCount, false, word);
                if (!(status = appendWord(status, word, sequence))) return status;
            }
            for (uint8_t wordIndex = 0U; wordIndex < count * 2U; ++wordIndex) {
                const uint8_t extIndex = static_cast<uint8_t>(instruction.rd * 2U + wordIndex);
                const uint16_t stateOffset = static_cast<uint16_t>(
                    offsetof(Arm32State, ext) + extIndex * sizeof(uint32_t));
                const int32_t guestOffset = static_cast<int32_t>(wordIndex) * 4;
                if (pop) {
                    if (!(status = appendMemoryTransfer(AOT32IROp::LoadWord,
                                                         AOT32ExecutionABI::kScratchMask, rn,
                                                         guestOffset, sequence))) return status;
                    status = AArch64Encoder::storeUnsignedImmediate32(
                        AOT32ExecutionABI::kScratchMask, AOT32ExecutionABI::kStatePointer,
                        stateOffset, word);
                    if (!(status = appendWord(status, word, sequence))) return status;
                } else {
                    status = AArch64Encoder::loadUnsignedImmediate32(
                        AOT32ExecutionABI::kScratchMask, AOT32ExecutionABI::kStatePointer,
                        stateOffset, word);
                    if (!(status = appendWord(status, word, sequence))) return status;
                    if (!(status = appendMemoryTransfer(AOT32IROp::StoreWord,
                                                         AOT32ExecutionABI::kScratchMask, rn,
                                                         guestOffset, sequence))) return status;
                }
            }
            if (!pop) return core::Status::ok();
            status = AArch64Encoder::addImmediate32(rn, rn, byteCount, false, word);
            return appendWord(status, word, sequence);
        }

        case AOT32IROp::LoadDouble:
        case AOT32IROp::StoreDouble: {
            if (instruction.rd >= 32U)
                return invalid("AOT32 VFP D register is out of range");
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            const uint16_t stateOffset = static_cast<uint16_t>(
                offsetof(Arm32State, ext) + instruction.rd * 2U * sizeof(uint32_t));
            const int32_t guestOffset = instruction.signedImmediate();
            const bool load = instruction.op == AOT32IROp::LoadDouble;
            for (uint8_t wordIndex = 0U; wordIndex < 2U; ++wordIndex) {
                const int32_t offset = guestOffset + static_cast<int32_t>(wordIndex) * 4;
                const uint16_t extOffset = static_cast<uint16_t>(
                    stateOffset + wordIndex * sizeof(uint32_t));
                if (load) {
                    if (!(status = appendMemoryTransfer(AOT32IROp::LoadWord,
                                                         kScratchMask, rn, offset, sequence)))
                        return status;
                    status = AArch64Encoder::storeUnsignedImmediate32(
                        kScratchMask, AOT32ExecutionABI::kStatePointer, extOffset, word);
                } else {
                    status = AArch64Encoder::loadUnsignedImmediate32(
                        kScratchMask, AOT32ExecutionABI::kStatePointer, extOffset, word);
                    if (!(status = appendWord(status, word, sequence))) return status;
                    status = appendMemoryTransfer(AOT32IROp::StoreWord,
                                                  kScratchMask, rn, offset, sequence);
                    if (!status) return status;
                    continue;
                }
                if (!(status = appendWord(status, word, sequence))) return status;
            }
            return core::Status::ok();
        }

        case AOT32IROp::LoadLiteralDouble: {
            if (instruction.rd >= 32U)
                return invalid("AOT32 VFP literal D register is out of range");
            const uint16_t stateOffset = static_cast<uint16_t>(
                offsetof(Arm32State, ext) + instruction.rd * 2U * sizeof(uint32_t));
            for (uint8_t wordIndex = 0U; wordIndex < 2U; ++wordIndex) {
                const uint32_t address = instruction.targetPC + wordIndex * 4U;
                if (!(status = appendAbsoluteGuestPointer(address, sequence))) return status;
                if (!(status = appendNativeTransfer(AOT32IROp::LoadWord,
                                                     kScratchMask, sequence))) return status;
                status = AArch64Encoder::storeUnsignedImmediate32(
                    kScratchMask, AOT32ExecutionABI::kStatePointer,
                    static_cast<uint16_t>(stateOffset + wordIndex * sizeof(uint32_t)), word);
                if (!(status = appendWord(status, word, sequence))) return status;
            }
            return core::Status::ok();
        }

        case AOT32IROp::LoadDRegisters:
        case AOT32IROp::StoreDRegisters: {
            const uint8_t count = static_cast<uint8_t>(instruction.immediate);
            if (count == 0U || count > 4U || instruction.rd >= 32U ||
                static_cast<uint16_t>(instruction.rd) + count > 32U) {
                return invalid("AOT32 VFP D-register list is invalid");
            }
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            const bool load = instruction.op == AOT32IROp::LoadDRegisters;
            for (uint8_t wordIndex = 0U; wordIndex < count * 2U; ++wordIndex) {
                const uint8_t extIndex = static_cast<uint8_t>(instruction.rd * 2U + wordIndex);
                const uint16_t stateOffset = static_cast<uint16_t>(
                    offsetof(Arm32State, ext) + extIndex * sizeof(uint32_t));
                const int32_t guestOffset = static_cast<int32_t>(wordIndex) * 4;
                if (load) {
                    if (!(status = appendMemoryTransfer(AOT32IROp::LoadWord,
                                                         AOT32ExecutionABI::kScratchMask, rn,
                                                         guestOffset, sequence))) return status;
                    status = AArch64Encoder::storeUnsignedImmediate32(
                        AOT32ExecutionABI::kScratchMask, AOT32ExecutionABI::kStatePointer,
                        stateOffset, word);
                    if (!(status = appendWord(status, word, sequence))) return status;
                } else {
                    status = AArch64Encoder::loadUnsignedImmediate32(
                        AOT32ExecutionABI::kScratchMask, AOT32ExecutionABI::kStatePointer,
                        stateOffset, word);
                    if (!(status = appendWord(status, word, sequence))) return status;
                    if (!(status = appendMemoryTransfer(AOT32IROp::StoreWord,
                                                         AOT32ExecutionABI::kScratchMask, rn,
                                                         guestOffset, sequence))) return status;
                }
            }
            if (!instruction.memoryWriteback) return core::Status::ok();
            if (instruction.rm != kAOT32InvalidRegister) {
                if (!(status = resolveRegister(registers, instruction.rm, rm))) return status;
                status = AArch64Encoder::addRegister32(rn, rn, rm, false, word);
            } else {
                status = AArch64Encoder::addImmediate32(
                    rn, rn, static_cast<uint16_t>(count * 8U), false, word);
            }
            return appendWord(status, word, sequence);
        }

        case AOT32IROp::CompareImmediate:
            if (instruction.flagsWritten != kAOT32FlagsNZCV) return unsupported("AOT32 CMP must materialize full NZCV");
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (instruction.immediate <= 0x0FFFU) {
                status = AArch64Encoder::subImmediate32(31U, rn,
                    static_cast<uint16_t>(instruction.immediate), true, word);
            } else {
                if (!(status = appendMoveImmediate(kGuestAddressScratch, instruction.immediate, sequence))) return status;
                status = AArch64Encoder::subRegister32(31U, rn, kGuestAddressScratch, true, word);
            }
            return appendWord(status, word, sequence);

        case AOT32IROp::CompareNegativeImmediate:
            if (instruction.flagsWritten != kAOT32FlagsNZCV) return unsupported("AOT32 CMN must materialize full NZCV");
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (instruction.immediate <= 0x0FFFU) {
                status = AArch64Encoder::addImmediate32(31U, rn,
                    static_cast<uint16_t>(instruction.immediate), true, word);
            } else {
                if (!(status = appendMoveImmediate(kGuestAddressScratch, instruction.immediate, sequence))) return status;
                status = AArch64Encoder::addRegister32(31U, rn, kGuestAddressScratch, true, word);
            }
            return appendWord(status, word, sequence);

        case AOT32IROp::CompareRegister:
            if (instruction.flagsWritten != kAOT32FlagsNZCV) return unsupported("AOT32 CMP register must materialize full NZCV");
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (!(status = appendShiftedOperand(instruction, registers, rm, sequence))) return status;
            status = AArch64Encoder::subRegister32(31U, rn, rm, true, word);
            return appendWord(status, word, sequence);

        case AOT32IROp::TestImmediate:
            if (instruction.flagsWritten != kAOT32FlagsNZC)
                return unsupported("AOT32 TST immediate requires NZC semantics");
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (!(status = appendMoveImmediate(kGuestAddressScratch, instruction.immediate, sequence))) return status;
            status = AArch64Encoder::andRegister32(kGuestAddressScratch, rn,
                                                   kGuestAddressScratch, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            return appendNZWithCarryPreservingV(
                kGuestAddressScratch, instruction.carryPolicy, sequence);

        case AOT32IROp::AddImmediate:
        case AOT32IROp::SubImmediate: {
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (instruction.flagsWritten != 0 && instruction.flagsWritten != kAOT32FlagsNZCV) return unsupported("AOT32 add/sub immediate has unsupported partial flag writes");
            const bool setFlags = instruction.flagsWritten == kAOT32FlagsNZCV;
            if (instruction.immediate <= 0x0FFFU) {
                status = instruction.op == AOT32IROp::AddImmediate
                    ? AArch64Encoder::addImmediate32(rd, rn, static_cast<uint16_t>(instruction.immediate), setFlags, word)
                    : AArch64Encoder::subImmediate32(rd, rn, static_cast<uint16_t>(instruction.immediate), setFlags, word);
            } else {
                if (!(status = appendMoveImmediate(kGuestAddressScratch, instruction.immediate, sequence))) return status;
                status = instruction.op == AOT32IROp::AddImmediate
                    ? AArch64Encoder::addRegister32(rd, rn, kGuestAddressScratch, setFlags, word)
                    : AArch64Encoder::subRegister32(rd, rn, kGuestAddressScratch, setFlags, word);
            }
            return appendWord(status, word, sequence);
        }

        case AOT32IROp::AddRegister:
        case AOT32IROp::SubRegister: {
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (!(status = appendShiftedOperand(instruction, registers, rm, sequence))) return status;
            if (instruction.flagsWritten != 0 && instruction.flagsWritten != kAOT32FlagsNZCV) return unsupported("AOT32 add/sub register has unsupported partial flag writes");
            const bool setFlags = instruction.flagsWritten == kAOT32FlagsNZCV;
            status = instruction.op == AOT32IROp::AddRegister
                ? AArch64Encoder::addRegister32(rd, rn, rm, setFlags, word)
                : AArch64Encoder::subRegister32(rd, rn, rm, setFlags, word);
            return appendWord(status, word, sequence);
        }

        case AOT32IROp::AndRegister:
        case AOT32IROp::OrRegister: {
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (!(status = appendShiftedOperand(instruction, registers, rm, sequence))) return status;
            status = instruction.op == AOT32IROp::AndRegister
                ? AArch64Encoder::andRegister32(rd, rn, rm, word)
                : AArch64Encoder::orrRegister32(rd, rn, rm, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            if (instruction.flagsWritten == 0U) return core::Status::ok();
            if (instruction.flagsWritten == kAOT32FlagsNZ)
                return appendNZPreservingCV(rd, sequence);
            return unsupported("AOT32 logical register flag behavior is not implemented");
        }

        case AOT32IROp::AndImmediate:
        case AOT32IROp::OrImmediate:
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (!(status = appendMoveImmediate(kGuestAddressScratch, instruction.immediate, sequence))) return status;
            status = instruction.op == AOT32IROp::AndImmediate
                ? AArch64Encoder::andRegister32(rd, rn, kGuestAddressScratch, word)
                : AArch64Encoder::orrRegister32(rd, rn, kGuestAddressScratch, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            if (instruction.flagsWritten == 0U) return core::Status::ok();
            if (instruction.flagsWritten == kAOT32FlagsNZ)
                return appendNZPreservingCV(rd, sequence);
            if (instruction.flagsWritten == kAOT32FlagsNZC)
                return appendNZWithCarryPreservingV(rd, instruction.carryPolicy, sequence);
            return unsupported("AOT32 logical immediate flag behavior is not implemented");

        case AOT32IROp::BitClearImmediate:
            if (instruction.flagsWritten != 0) return unsupported("AOT32 BIC immediate flag behavior is not implemented");
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (!(status = appendMoveImmediate(kGuestAddressScratch, instruction.immediate, sequence))) return status;
            status = AArch64Encoder::bicRegister32(rd, rn, kGuestAddressScratch, word);
            return appendWord(status, word, sequence);

        case AOT32IROp::BitClearRegister:
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (!(status = appendShiftedOperand(instruction, registers, rm, sequence))) return status;
            status = AArch64Encoder::bicRegister32(rd, rn, rm, word);
            if (!(status = appendWord(status, word, sequence))) return status;
            if (instruction.flagsWritten == 0U) return core::Status::ok();
            if (instruction.flagsWritten == kAOT32FlagsNZ)
                return appendNZPreservingCV(rd, sequence);
            return unsupported("AOT32 BIC register flag behavior is not implemented");

        case AOT32IROp::LoadDoubleWord:
        case AOT32IROp::StoreDoubleWord: {
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (!(status = resolveRegister(registers, instruction.rm, rm))) return status;
            const int32_t offset = instruction.signedImmediate();
            const int32_t addressOffset = instruction.memoryPreIndexed ? offset : 0;
            const AOT32IROp transfer = instruction.op == AOT32IROp::LoadDoubleWord
                ? AOT32IROp::LoadWord : AOT32IROp::StoreWord;
            if (!(status = appendMemoryTransfer(transfer, rd, rn, addressOffset, sequence)))
                return status;
            if (!(status = appendMemoryTransfer(transfer, rm, rn, addressOffset + 4, sequence)))
                return status;
            if (instruction.memoryWriteback)
                return appendAddSignedImmediate(rn, rn, offset, sequence);
            return core::Status::ok();
        }

        case AOT32IROp::LoadWord:
        case AOT32IROp::StoreWord:
        case AOT32IROp::LoadByte:
        case AOT32IROp::LoadSignedByte:
        case AOT32IROp::StoreByte:
        case AOT32IROp::LoadHalfword:
        case AOT32IROp::LoadSignedHalfword:
        case AOT32IROp::StoreHalfword:
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (instruction.rm != kAOT32InvalidRegister) {
                if (instruction.memoryWriteback || !instruction.memoryPreIndexed)
                    return unsupported("AOT32 register-offset memory writeback is not implemented");
                if (!(status = appendShiftedOperand(instruction, registers, rm, sequence)))
                    return status;
                return appendMemoryTransferRegister(instruction.op, rd, rn, rm, sequence);
            }
            {
                const int32_t offset = instruction.signedImmediate();
                const int32_t addressOffset = instruction.memoryPreIndexed ? offset : 0;
                if (!(status = appendMemoryTransfer(instruction.op, rd, rn, addressOffset, sequence))) return status;
                if (instruction.memoryWriteback)
                    return appendAddSignedImmediate(rn, rn, offset, sequence);
                return core::Status::ok();
            }

        case AOT32IROp::LoadLiteralWord:
            if (!(status = resolveRegister(registers, instruction.rd, rd))) return status;
            return appendLiteralWordLoad(rd, instruction.targetPC, sequence);

        case AOT32IROp::StoreMultipleRegisters:
        case AOT32IROp::LoadMultipleRegisters: {
            const uint16_t mask = instruction.registerMask();
            if (mask == 0U || (mask & ((1U << 13U) | (1U << 15U))) != 0U)
                return unsupported("AOT32 multiple-register mask is unsupported");
            if (!(status = resolveRegister(registers, instruction.rn, rn))) return status;
            if (instruction.memoryWriteback &&
                (mask & (static_cast<uint16_t>(1U) << instruction.rn)) != 0U)
                return unsupported("AOT32 multiple-register writeback overlaps transfer list");
            const bool load = instruction.op == AOT32IROp::LoadMultipleRegisters;
            uint16_t offset = 0U;
            for (uint8_t guest = 0U; guest <= 14U; ++guest) {
                if ((mask & (static_cast<uint16_t>(1U) << guest)) == 0U) continue;
                uint8_t host = 0U;
                if (!(status = resolveRegister(registers, guest, host))) return status;
                if (!(status = appendMemoryTransfer(
                        load ? AOT32IROp::LoadWord : AOT32IROp::StoreWord,
                        host, rn, offset, sequence))) return status;
                offset = static_cast<uint16_t>(offset + 4U);
            }
            if (!instruction.memoryWriteback) return core::Status::ok();
            status = AArch64Encoder::addImmediate32(rn, rn, offset, false, word);
            return appendWord(status, word, sequence);
        }

        case AOT32IROp::PushRegisters:
            return appendPushRegisters(instruction.registerMask(), registers, sequence);
        case AOT32IROp::PopRegisters:
            if ((instruction.registerMask() & (1U << 15U)) != 0) return invalid("terminal POP with PC reached AOT32 data emitter");
            return appendPopRegisters(instruction.registerMask(), registers, false, sequence);

        case AOT32IROp::BranchZero:
        case AOT32IROp::BranchNonZero:
        case AOT32IROp::BranchDirect:
        case AOT32IROp::CallDirect:
        case AOT32IROp::BranchRegister:
        case AOT32IROp::CallRegister:
        case AOT32IROp::LoadPCWord:
        case AOT32IROp::SupervisorCall:
            return invalid("control-flow instruction reached AOT32 data emitter");
    }
    return unsupported("unknown AOT32 IR operation");
}

}  // namespace

AOT32RegisterMap AOT32RegisterMap::mosaicDefault() {
    AOT32RegisterMap map;
    map.guestToHost.fill(kInvalidHostRegister);
    for (uint8_t guest = 0; guest <= 12U; ++guest) map.guestToHost[guest] = static_cast<uint8_t>(guest + 3U);
    map.guestToHost[13] = AOT32ExecutionABI::kGuestSP;
    map.guestToHost[14] = AOT32ExecutionABI::kGuestLR;
    map.guestToHost[15] = kInvalidHostRegister;
    return map;
}

core::Status AOT32RegisterMap::validate() const {
    std::array<bool, 31> used{};
    for (uint8_t guest = 0; guest <= 14U; ++guest) {
        const uint8_t host = guestToHost[guest];
        if (host >= 31U) return invalid("AOT32 register map contains an invalid host register");
        if (host <= AOT32ExecutionABI::kTargetBlockPointer ||
            host == kScratchOldFlags || host == kScratchNewFlags ||
            host == kAppleReservedRegister || host == kScratchMask ||
            host == AOT32ExecutionABI::kCPSRShadow || host == kGuestMemoryBase ||
            host == kGuestAddressScratch) return invalid("AOT32 register map collides with runtime/scratch host registers");
        if (used[host]) return invalid("AOT32 register map aliases two guest registers");
        used[host] = true;
    }
    if (guestToHost[15] != kInvalidHostRegister) return invalid("AOT32 guest PC must not be mapped as a normal host register");
    return core::Status::ok();
}

core::Status AOT32RegisterMap::resolve(uint8_t guestRegister, uint8_t& hostRegister) const {
    if (guestRegister >= guestToHost.size() || guestRegister == 15U) return unsupported("AOT32 guest PC cannot be resolved as a cached host register");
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
    if (block.instructions.empty() || block.guestSize == 0) return invalid("AOT32 emitter received an empty basic block");

    for (size_t index = 0; index < block.instructions.size(); ++index) {
        const auto& instruction = block.instructions[index];
        if (instruction.terminatesBasicBlock()) {
            if (index + 1U != block.instructions.size()) return invalid("AOT32 basic block contains instructions after its terminal");
            if (instruction.op == AOT32IROp::PopRegisters) {
                std::vector<uint32_t> sequence;
                sequence.reserve(48);
                status = appendPopRegisters(instruction.registerMask(), registers, true, sequence);
                if (!status) return status;
                status = appendPredicated(instruction.condition, sequence, out.words);
                if (!status) return status;
            }
            out.hasTerminal = true;
            out.terminal = instruction;
            continue;
        }
        std::vector<uint32_t> sequence;
        sequence.reserve(48);
        status = emitDataInstruction(instruction, registers, sequence);
        if (!status) return status;
        status = appendPredicated(instruction.condition, sequence, out.words);
        if (!status) return status;
    }
    if (!out.hasTerminal) return unsupported("AOT32 emitted block has no control-flow/runtime boundary");
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
