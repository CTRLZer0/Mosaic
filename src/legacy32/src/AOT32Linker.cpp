/*
 * Mosaic — AOT32 graph linker.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 implementation. See docs/legacy32/PROVENANCE.md.
 */
#include <AOT32Linker.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>

#include <AArch64Encoder.h>
#include <AOT32ExecutionABI.h>

namespace mosaic::legacy32 {
namespace {

struct RelativeFixup {
    size_t wordIndex = 0;
    AOT32BlockKey target;
};

struct PendingBlock {
    const AOT32CompiledBlock* source = nullptr;
    std::vector<uint32_t> words;
    std::vector<RelativeFixup> fixups;
    size_t bodyWordOffset = 0;
};

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

uint64_t packedKey(AOT32BlockKey key) {
    return (static_cast<uint64_t>(key.guestPC) << 1U) |
           (key.mode == AOT32BlockMode::Thumb ? 1U : 0U);
}

bool keyLess(AOT32BlockKey lhs, AOT32BlockKey rhs) {
    if (lhs.guestPC != rhs.guestPC) return lhs.guestPC < rhs.guestPC;
    return static_cast<uint8_t>(lhs.mode) < static_cast<uint8_t>(rhs.mode);
}

AOT32Condition inverseCondition(AOT32Condition condition) {
    return static_cast<AOT32Condition>(static_cast<uint8_t>(condition) ^ 1U);
}

core::Status appendWord(core::Status status, uint32_t word,
                        std::vector<uint32_t>& words) {
    if (!status) return status;
    words.push_back(word);
    return core::Status::ok();
}

core::Status appendConstant32(uint8_t destination,
                              uint32_t value,
                              std::vector<uint32_t>& words) {
    uint32_t word = 0;
    auto status = AArch64Encoder::movz32(destination,
                                         static_cast<uint16_t>(value & 0xFFFFU),
                                         0, word);
    if (!(status = appendWord(status, word, words))) return status;
    const uint16_t high = static_cast<uint16_t>(value >> 16U);
    if (high != 0) {
        status = AArch64Encoder::movk32(destination, high, 16, word);
        if (!(status = appendWord(status, word, words))) return status;
    }
    return core::Status::ok();
}

core::Status appendLoad(uint8_t destination,
                        uint8_t base,
                        size_t offset,
                        std::vector<uint32_t>& words) {
    if (offset > std::numeric_limits<uint16_t>::max()) {
        return invalid("AOT32 state load offset exceeds encoder range");
    }
    uint32_t word = 0;
    auto status = AArch64Encoder::loadUnsignedImmediate32(
        destination, base, static_cast<uint16_t>(offset), word);
    return appendWord(status, word, words);
}

core::Status appendStore(uint8_t source,
                         uint8_t base,
                         size_t offset,
                         std::vector<uint32_t>& words) {
    if (offset > std::numeric_limits<uint16_t>::max()) {
        return invalid("AOT32 state store offset exceeds encoder range");
    }
    uint32_t word = 0;
    auto status = AArch64Encoder::storeUnsignedImmediate32(
        source, base, static_cast<uint16_t>(offset), word);
    return appendWord(status, word, words);
}

core::Status appendStoreConstant(uint32_t value,
                                 uint8_t base,
                                 size_t offset,
                                 std::vector<uint32_t>& words) {
    auto status = appendConstant32(AOT32ExecutionABI::kScratchNewFlags, value, words);
    if (!status) return status;
    return appendStore(AOT32ExecutionABI::kScratchNewFlags, base, offset, words);
}

core::Status appendLoadPCWordTarget(const AOT32IRInstruction& terminal,
                                    const AOT32RegisterMap& registers,
                                    std::vector<uint32_t>& words) {
    uint8_t base = 0;
    auto status = registers.resolve(terminal.rn, base);
    if (!status) return status;

    const int32_t offset = terminal.signedImmediate();
    const int64_t magnitude = offset < 0 ? -static_cast<int64_t>(offset) : offset;
    if (magnitude > 0x0FFF)
        return invalid("AOT32 LDR-PC offset exceeds immediate lowering range");

    uint32_t word = 0;
    status = offset < 0
        ? AArch64Encoder::subImmediate32(AOT32ExecutionABI::kGuestAddressScratch, base,
                                         static_cast<uint16_t>(magnitude), false, word)
        : AArch64Encoder::addImmediate32(AOT32ExecutionABI::kGuestAddressScratch, base,
                                         static_cast<uint16_t>(magnitude), false, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::addRegister64(AOT32ExecutionABI::kGuestAddressScratch,
                                            AOT32ExecutionABI::kGuestMemoryBase,
                                            AOT32ExecutionABI::kGuestAddressScratch, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::loadUnsignedImmediate32(AOT32ExecutionABI::kGuestAddressScratch,
                                                      AOT32ExecutionABI::kGuestAddressScratch,
                                                      0U, word);
    return appendWord(status, word, words);
}

core::Status appendHostSaveFrame(std::vector<uint32_t>& words) {
    uint32_t word = 0;
    auto status = AArch64Encoder::subImmediate64(
        31U, 31U, AOT32ExecutionABI::kHostSaveAreaBytes, false, word);
    if (!(status = appendWord(status, word, words))) return status;

    uint16_t offset = 0;
    for (uint8_t reg = AOT32ExecutionABI::kHostSavedFirst;
         reg <= AOT32ExecutionABI::kHostSavedLast; ++reg) {
        status = AArch64Encoder::storeUnsignedImmediate64(reg, 31U, offset, word);
        if (!(status = appendWord(status, word, words))) return status;
        offset = static_cast<uint16_t>(offset + sizeof(uint64_t));
    }
    return core::Status::ok();
}

core::Status appendHostRestoreFrame(std::vector<uint32_t>& words) {
    uint32_t word = 0;
    core::Status status;
    uint16_t offset = 0;
    for (uint8_t reg = AOT32ExecutionABI::kHostSavedFirst;
         reg <= AOT32ExecutionABI::kHostSavedLast; ++reg) {
        status = AArch64Encoder::loadUnsignedImmediate64(reg, 31U, offset, word);
        if (!(status = appendWord(status, word, words))) return status;
        offset = static_cast<uint16_t>(offset + sizeof(uint64_t));
    }

    status = AArch64Encoder::addImmediate64(
        31U, 31U, AOT32ExecutionABI::kHostSaveAreaBytes, false, word);
    return appendWord(status, word, words);
}

core::Status appendEntryTrampoline(const AOT32RegisterMap& registers,
                                   std::vector<uint32_t>& words) {
    auto status = appendHostSaveFrame(words);
    if (!status) return status;

    // x3 is the fourth host ABI argument only until guest r0 is loaded into w3.
    // Preserve the direct guest-memory arena base in reserved x23 first.
    uint32_t word = 0;
    status = AArch64Encoder::orrRegister64(
        AOT32ExecutionABI::kGuestMemoryBase, 31U,
        AOT32ExecutionABI::kGuestMemoryArgument, word);
    if (!(status = appendWord(status, word, words))) return status;

    for (uint8_t guest = 0; guest <= 12U; ++guest) {
        uint8_t host = 0;
        status = registers.resolve(guest, host);
        if (!status) return status;
        status = appendLoad(host, AOT32ExecutionABI::kStatePointer,
                            offsetof(Arm32State, r) + guest * sizeof(uint32_t), words);
        if (!status) return status;
    }

    uint8_t hostSP = 0;
    uint8_t hostLR = 0;
    status = registers.resolve(13, hostSP);
    if (!status) return status;
    if (!(status = registers.resolve(14, hostLR))) return status;
    if (!(status = appendLoad(hostSP, AOT32ExecutionABI::kStatePointer,
                              offsetof(Arm32State, sp), words))) return status;
    if (!(status = appendLoad(hostLR, AOT32ExecutionABI::kStatePointer,
                              offsetof(Arm32State, lr), words))) return status;
    if (!(status = appendLoad(AOT32ExecutionABI::kCPSRShadow,
                              AOT32ExecutionABI::kStatePointer,
                              offsetof(Arm32State, cpsr), words))) return status;

    status = AArch64Encoder::writeNZCV(AOT32ExecutionABI::kCPSRShadow, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::branchRegister(AOT32ExecutionABI::kTargetBlockPointer, word);
    return appendWord(status, word, words);
}

core::Status appendCPSRSpill(AOT32BlockMode mode,
                             std::vector<uint32_t>& words) {
    uint32_t word = 0;
    auto status = AArch64Encoder::readNZCV(AOT32ExecutionABI::kScratchOldFlags, word);
    if (!(status = appendWord(status, word, words))) return status;

    if (!(status = appendConstant32(AOT32ExecutionABI::kScratchNewFlags,
                                    0x0FFFFFFFU, words))) return status;
    status = AArch64Encoder::andRegister32(AOT32ExecutionABI::kCPSRShadow,
                                           AOT32ExecutionABI::kCPSRShadow,
                                           AOT32ExecutionABI::kScratchNewFlags, word);
    if (!(status = appendWord(status, word, words))) return status;
    status = AArch64Encoder::orrRegister32(AOT32ExecutionABI::kCPSRShadow,
                                           AOT32ExecutionABI::kCPSRShadow,
                                           AOT32ExecutionABI::kScratchOldFlags, word);
    if (!(status = appendWord(status, word, words))) return status;

    if (!(status = appendConstant32(AOT32ExecutionABI::kScratchNewFlags,
                                    0xFFFFFFDFU, words))) return status;
    status = AArch64Encoder::andRegister32(AOT32ExecutionABI::kCPSRShadow,
                                           AOT32ExecutionABI::kCPSRShadow,
                                           AOT32ExecutionABI::kScratchNewFlags, word);
    if (!(status = appendWord(status, word, words))) return status;
    if (mode == AOT32BlockMode::Thumb) {
        if (!(status = appendConstant32(AOT32ExecutionABI::kScratchNewFlags,
                                        1U << 5U, words))) return status;
        status = AArch64Encoder::orrRegister32(AOT32ExecutionABI::kCPSRShadow,
                                               AOT32ExecutionABI::kCPSRShadow,
                                               AOT32ExecutionABI::kScratchNewFlags, word);
        if (!(status = appendWord(status, word, words))) return status;
    }

    return appendStore(AOT32ExecutionABI::kCPSRShadow,
                       AOT32ExecutionABI::kStatePointer,
                       offsetof(Arm32State, cpsr), words);
}

core::Status appendStateSpill(const AOT32RegisterMap& registers,
                              AOT32BlockMode mode,
                              uint32_t boundaryPC,
                              std::vector<uint32_t>& words) {
    for (uint8_t guest = 0; guest <= 12U; ++guest) {
        uint8_t host = 0;
        auto status = registers.resolve(guest, host);
        if (!status) return status;
        status = appendStore(host, AOT32ExecutionABI::kStatePointer,
                             offsetof(Arm32State, r) + guest * sizeof(uint32_t), words);
        if (!status) return status;
    }

    uint8_t hostSP = 0;
    uint8_t hostLR = 0;
    auto status = registers.resolve(13, hostSP);
    if (!status) return status;
    if (!(status = registers.resolve(14, hostLR))) return status;
    if (!(status = appendStore(hostSP, AOT32ExecutionABI::kStatePointer,
                               offsetof(Arm32State, sp), words))) return status;
    if (!(status = appendStore(hostLR, AOT32ExecutionABI::kStatePointer,
                               offsetof(Arm32State, lr), words))) return status;
    if (!(status = appendStoreConstant(boundaryPC,
                                       AOT32ExecutionABI::kStatePointer,
                                       offsetof(Arm32State, pc), words))) return status;
    return appendCPSRSpill(mode, words);
}

core::Status appendExitRecord(AOT32RuntimeExitReason reason,
                              const AOT32IRInstruction& terminal,
                              const AOT32RegisterMap& registers,
                              AOT32BlockMode sourceMode,
                              std::vector<uint32_t>& words) {
    uint32_t word = 0;
    auto status = appendStoreConstant(static_cast<uint32_t>(reason),
                                      AOT32ExecutionABI::kExitPointer,
                                      offsetof(AOT32RuntimeExit, reason), words);
    if (!status) return status;
    if (!(status = appendStoreConstant(terminal.guestPC,
                                       AOT32ExecutionABI::kExitPointer,
                                       offsetof(AOT32RuntimeExit, boundaryPC), words))) return status;

    if (terminal.op == AOT32IROp::BranchRegister ||
        terminal.op == AOT32IROp::CallRegister) {
        uint8_t targetRegister = 0;
        if (!(status = registers.resolve(terminal.rm, targetRegister))) return status;
        if (!(status = appendStore(targetRegister,
                                   AOT32ExecutionABI::kExitPointer,
                                   offsetof(AOT32RuntimeExit, targetAddress), words))) return status;
    } else if ((terminal.op == AOT32IROp::PopRegisters &&
                (terminal.registerMask() & (1U << 15U)) != 0) ||
               terminal.op == AOT32IROp::LoadPCWord) {
        if (!(status = appendStore(AOT32ExecutionABI::kGuestAddressScratch,
                                   AOT32ExecutionABI::kExitPointer,
                                   offsetof(AOT32RuntimeExit, targetAddress), words))) return status;
    } else if (!(status = appendStoreConstant(0,
                                               AOT32ExecutionABI::kExitPointer,
                                               offsetof(AOT32RuntimeExit, targetAddress), words))) {
        return status;
    }

    const uint32_t resumePC =
        terminal.op == AOT32IROp::CallRegister ||
        terminal.op == AOT32IROp::SupervisorCall
            ? terminal.fallthroughPC
            : 0U;
    if (!(status = appendStoreConstant(resumePC,
                                       AOT32ExecutionABI::kExitPointer,
                                       offsetof(AOT32RuntimeExit, resumePC), words))) return status;
    if (!(status = appendStoreConstant(terminal.op == AOT32IROp::SupervisorCall
                                           ? terminal.immediate
                                           : 0U,
                                       AOT32ExecutionABI::kExitPointer,
                                       offsetof(AOT32RuntimeExit, immediate), words))) return status;

    const bool dynamicMode = terminal.op == AOT32IROp::BranchRegister ||
                             terminal.op == AOT32IROp::CallRegister ||
                             terminal.op == AOT32IROp::LoadPCWord ||
                             terminal.op == AOT32IROp::PopRegisters;
    const AOT32TargetMode mode = dynamicMode
        ? AOT32TargetMode::FromAddressBit0
        : (sourceMode == AOT32BlockMode::Thumb
               ? AOT32TargetMode::Thumb
               : AOT32TargetMode::Arm);
    if (!(status = appendStoreConstant(static_cast<uint32_t>(mode),
                                       AOT32ExecutionABI::kExitPointer,
                                       offsetof(AOT32RuntimeExit, targetMode), words))) return status;

    if (!(status = appendHostRestoreFrame(words))) return status;
    status = AArch64Encoder::returnRegister(AOT32ExecutionABI::kHostLinkRegister, word);
    return appendWord(status, word, words);
}

core::Status appendRuntimeExit(AOT32RuntimeExitReason reason,
                               const AOT32IRInstruction& terminal,
                               const AOT32RegisterMap& registers,
                               AOT32BlockMode sourceMode,
                               std::vector<uint32_t>& words) {
    if (terminal.op == AOT32IROp::CallRegister) {
        const uint32_t guestReturn = terminal.fallthroughPC |
            (sourceMode == AOT32BlockMode::Thumb ? 1U : 0U);
        auto status = appendConstant32(AOT32ExecutionABI::kGuestLR, guestReturn, words);
        if (!status) return status;
    }

    auto status = appendStateSpill(registers, sourceMode, terminal.guestPC, words);
    if (!status) return status;
    return appendExitRecord(reason, terminal, registers, sourceMode, words);
}

core::Status directTargetMode(AOT32TargetMode target,
                              AOT32BlockMode& mode) {
    switch (target) {
        case AOT32TargetMode::Arm:
            mode = AOT32BlockMode::Arm;
            return core::Status::ok();
        case AOT32TargetMode::Thumb:
            mode = AOT32BlockMode::Thumb;
            return core::Status::ok();
        case AOT32TargetMode::FromAddressBit0:
            return invalid("AOT32 direct control-flow target has dynamic instruction mode");
    }
    return invalid("AOT32 direct control-flow target has invalid instruction mode");
}

core::Status appendBranchPlaceholder(AOT32BlockKey target,
                                     PendingBlock& block) {
    block.fixups.push_back({block.words.size(), target});
    block.words.push_back(0);
    return core::Status::ok();
}

core::Status appendTerminal(PendingBlock& block,
                            const AOT32RegisterMap& registers) {
    const auto& terminal = block.source->emitted.terminal;
    const AOT32BlockMode sourceMode = block.source->key.mode;
    core::Status status;

    switch (terminal.op) {
        case AOT32IROp::BranchZero:
        case AOT32IROp::BranchNonZero: {
            AOT32BlockMode targetMode;
            if (!(status = directTargetMode(terminal.targetMode, targetMode))) return status;
            uint8_t testRegister = 0;
            if (!(status = registers.resolve(terminal.rn, testRegister))) return status;

            // Invert the guest predicate locally to skip the taken-target B.
            // AArch64 CBZ/CBNZ do not modify NZCV, preserving guest APSR.
            uint32_t skipTaken = 0;
            const bool inverseNonZero = terminal.op == AOT32IROp::BranchZero;
            status = AArch64Encoder::compareBranchZero32(
                testRegister, 8, inverseNonZero, skipTaken);
            if (!(status = appendWord(status, skipTaken, block.words))) return status;
            if (!(status = appendBranchPlaceholder({terminal.targetPC, targetMode}, block))) {
                return status;
            }
            return appendBranchPlaceholder({terminal.fallthroughPC, sourceMode}, block);
        }

        case AOT32IROp::BranchDirect: {
            AOT32BlockMode targetMode;
            if (!(status = directTargetMode(terminal.targetMode, targetMode))) return status;
            const AOT32BlockKey target{terminal.targetPC, targetMode};
            if (terminal.condition == AOT32Condition::Always) {
                return appendBranchPlaceholder(target, block);
            }
            uint32_t localSkip = 0;
            status = AArch64Encoder::branchConditional(
                8, inverseCondition(terminal.condition), localSkip);
            if (!(status = appendWord(status, localSkip, block.words))) return status;
            if (!(status = appendBranchPlaceholder(target, block))) return status;
            return appendBranchPlaceholder({terminal.fallthroughPC, sourceMode}, block);
        }

        case AOT32IROp::CallDirect: {
            AOT32BlockMode targetMode;
            if (!(status = directTargetMode(terminal.targetMode, targetMode))) return status;

            std::vector<uint32_t> callSequence;
            const uint32_t guestReturn = terminal.fallthroughPC |
                (sourceMode == AOT32BlockMode::Thumb ? 1U : 0U);
            if (!(status = appendConstant32(AOT32ExecutionABI::kGuestLR,
                                            guestReturn, callSequence))) return status;

            if (terminal.condition != AOT32Condition::Always) {
                const int64_t falseOffset =
                    static_cast<int64_t>(callSequence.size() + 2U) * 4;
                uint32_t skip = 0;
                status = AArch64Encoder::branchConditional(
                    falseOffset, inverseCondition(terminal.condition), skip);
                if (!(status = appendWord(status, skip, block.words))) return status;
            }
            block.words.insert(block.words.end(), callSequence.begin(), callSequence.end());
            if (!(status = appendBranchPlaceholder({terminal.targetPC, targetMode}, block))) {
                return status;
            }
            if (terminal.condition != AOT32Condition::Always) {
                return appendBranchPlaceholder({terminal.fallthroughPC, sourceMode}, block);
            }
            return core::Status::ok();
        }

        case AOT32IROp::BranchRegister:
        case AOT32IROp::CallRegister:
        case AOT32IROp::LoadPCWord:
        case AOT32IROp::SupervisorCall:
        case AOT32IROp::PopRegisters: {
            if (terminal.op == AOT32IROp::PopRegisters &&
                (terminal.registerMask() & (1U << 15U)) == 0) {
                return invalid("AOT32 linker received non-terminal POP");
            }

            AOT32RuntimeExitReason reason = AOT32RuntimeExitReason::IndirectBranch;
            if (terminal.op == AOT32IROp::CallRegister) {
                reason = AOT32RuntimeExitReason::IndirectCall;
            } else if (terminal.op == AOT32IROp::SupervisorCall) {
                reason = AOT32RuntimeExitReason::SupervisorCall;
            }

            std::vector<uint32_t> exitSequence;
            if (terminal.op == AOT32IROp::LoadPCWord &&
                !(status = appendLoadPCWordTarget(terminal, registers, exitSequence))) {
                return status;
            }
            if (!(status = appendRuntimeExit(reason, terminal, registers,
                                             sourceMode, exitSequence))) return status;

            if (terminal.condition != AOT32Condition::Always) {
                if (!terminal.hasFallthrough()) {
                    return invalid("conditional AOT32 runtime exit has no fallthrough");
                }
                const int64_t falseOffset =
                    static_cast<int64_t>(exitSequence.size() + 1U) * 4;
                uint32_t skip = 0;
                status = AArch64Encoder::branchConditional(
                    falseOffset, inverseCondition(terminal.condition), skip);
                if (!(status = appendWord(status, skip, block.words))) return status;
                block.words.insert(block.words.end(), exitSequence.begin(), exitSequence.end());
                return appendBranchPlaceholder({terminal.fallthroughPC, sourceMode}, block);
            }

            block.words.insert(block.words.end(), exitSequence.begin(), exitSequence.end());
            return core::Status::ok();
        }

        default:
            return invalid("AOT32 linker received a non-terminal IR operation");
    }
}

uint64_t alignUp(uint64_t value, uint64_t alignment) {
    return (value + alignment - 1U) & ~(alignment - 1U);
}

}  // namespace

core::Status AOT32Linker::link(const AOT32CompiledGraph& graph,
                               const AOT32RegisterMap& registers,
                               const AOT32LinkConfig& config,
                               AOT32Artifact& out) {
    out = {};
    auto status = registers.validate();
    if (!status) return status;
    if (graph.blocks.empty()) return invalid("AOT32 linker received an empty graph");
    if (config.sourceArchitecture != loader::Architecture::Armv7 &&
        config.sourceArchitecture != loader::Architecture::Armv7s) {
        return invalid("AOT32 linker source architecture is not ARMv7/ARMv7s");
    }

    std::vector<const AOT32CompiledBlock*> ordered;
    ordered.reserve(graph.blocks.size());
    for (const auto& block : graph.blocks) ordered.push_back(&block);
    std::sort(ordered.begin(), ordered.end(), [](const auto* lhs, const auto* rhs) {
        return keyLess(lhs->key, rhs->key);
    });
    for (size_t index = 1; index < ordered.size(); ++index) {
        if (ordered[index - 1]->key == ordered[index]->key) {
            return invalid("AOT32 graph contains duplicate block keys");
        }
    }

    std::vector<uint32_t> codeWords;
    if (!(status = appendEntryTrampoline(registers, codeWords))) return status;
    const size_t trampolineWords = codeWords.size();

    std::vector<PendingBlock> pending;
    pending.reserve(ordered.size());
    for (const auto* compiled : ordered) {
        if (!compiled->emitted.hasTerminal) {
            return invalid("AOT32 compiled graph contains a block without terminal metadata");
        }
        PendingBlock block;
        block.source = compiled;
        block.words = compiled->emitted.words;
        if (!(status = appendTerminal(block, registers))) return status;
        if (block.words.empty()) return invalid("AOT32 linked block emitted no host instructions");
        pending.push_back(std::move(block));
    }

    std::unordered_map<uint64_t, size_t> bodyOffsets;
    size_t cursor = trampolineWords;
    for (auto& block : pending) {
        block.bodyWordOffset = cursor;
        if (!bodyOffsets.emplace(packedKey(block.source->key), cursor).second) {
            return invalid("AOT32 graph contains duplicate block keys");
        }
        if (block.words.size() > std::numeric_limits<size_t>::max() - cursor) {
            return invalid("AOT32 linked code size overflows host size_t");
        }
        cursor += block.words.size();
    }

    codeWords.reserve(cursor);
    for (auto& block : pending) {
        for (const auto& fixup : block.fixups) {
            const auto targetIt = bodyOffsets.find(packedKey(fixup.target));
            if (targetIt == bodyOffsets.end()) {
                return invalid("AOT32 direct branch target is missing from compiled graph");
            }
            if (fixup.wordIndex >= block.words.size()) {
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "AOT32 branch fixup points outside its block");
            }
            const size_t globalSource = block.bodyWordOffset + fixup.wordIndex;
            const size_t globalTarget = targetIt->second;
            constexpr size_t kMaxWordsForSignedByteOffset =
                static_cast<size_t>(std::numeric_limits<int64_t>::max() / 4);
            if (globalSource > kMaxWordsForSignedByteOffset ||
                globalTarget > kMaxWordsForSignedByteOffset) {
                return invalid("AOT32 branch layout exceeds signed host offset range");
            }
            const int64_t byteOffset =
                (static_cast<int64_t>(globalTarget) -
                 static_cast<int64_t>(globalSource)) * 4;
            uint32_t word = 0;
            status = AArch64Encoder::branch(byteOffset, word);
            if (!status) return status;
            block.words[fixup.wordIndex] = word;
        }
        codeWords.insert(codeWords.end(), block.words.begin(), block.words.end());
    }

    out.header.sourceArchitecture = static_cast<uint32_t>(config.sourceArchitecture);
    out.header.guestEntryPoint = graph.entry.guestPC;
    out.header.guestPreferredBase = config.guestPreferredBase;
    out.header.flags = kAOT32FlagSharedEntryTrampoline |
        (graph.entry.mode == AOT32BlockMode::Thumb ? kAOT32FlagEntryThumb : 0U);

    out.blocks.reserve(pending.size());
    for (const auto& block : pending) {
        if (block.bodyWordOffset > std::numeric_limits<uint64_t>::max() / sizeof(uint32_t)) {
            return invalid("AOT32 block host offset overflows uint64_t");
        }
        if (block.words.size() >
            std::numeric_limits<uint32_t>::max() / sizeof(uint32_t)) {
            return invalid("AOT32 translated block exceeds uint32_t code-size field");
        }

        AOT32BlockRecord record;
        record.guestPC = block.source->key.guestPC;
        record.guestSize = block.source->emitted.guestSize;
        record.hostCodeOffset =
            static_cast<uint64_t>(block.bodyWordOffset) * sizeof(uint32_t);
        record.hostCodeSize =
            static_cast<uint32_t>(block.words.size() * sizeof(uint32_t));
        record.mode = block.source->key.mode;
        out.blocks.push_back(record);
    }

    if (codeWords.size() > std::numeric_limits<size_t>::max() / sizeof(uint32_t)) {
        return invalid("AOT32 code byte size overflows host size_t");
    }
    out.code.reserve(codeWords.size() * sizeof(uint32_t));
    for (uint32_t word : codeWords) {
        out.code.push_back(static_cast<uint8_t>(word & 0xFFU));
        out.code.push_back(static_cast<uint8_t>((word >> 8U) & 0xFFU));
        out.code.push_back(static_cast<uint8_t>((word >> 16U) & 0xFFU));
        out.code.push_back(static_cast<uint8_t>((word >> 24U) & 0xFFU));
    }

    out.header.blockCount = out.blocks.size();
    out.header.thunkCount = 0;
    out.header.blockTableOffset = sizeof(AOT32Header);
    if (out.blocks.size() >
        std::numeric_limits<uint64_t>::max() / sizeof(AOT32BlockRecord)) {
        return invalid("AOT32 linked block table size overflows uint64_t");
    }
    const uint64_t blockBytes =
        static_cast<uint64_t>(out.blocks.size()) * sizeof(AOT32BlockRecord);
    if (blockBytes >
        std::numeric_limits<uint64_t>::max() - out.header.blockTableOffset) {
        return invalid("AOT32 linked block table overflows file offsets");
    }
    out.header.thunkTableOffset = out.header.blockTableOffset + blockBytes;
    if (out.header.thunkTableOffset >
        std::numeric_limits<uint64_t>::max() - (kAOT32CodeAlignment - 1U)) {
        return invalid("AOT32 linked code alignment overflows file offsets");
    }
    out.header.codeOffset = alignUp(out.header.thunkTableOffset, kAOT32CodeAlignment);
    out.header.codeSize = out.code.size();

    return AOT32Image::validate(out);
}

}  // namespace mosaic::legacy32
