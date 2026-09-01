/*
 * Mosaic — XEC trace planning
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECTracePlanner.h>

#include <exception>
#include <limits>
#include <memory>
#include <unordered_set>
#include <vector>

#include <mosaic/exec/XECTranslationCache.h>
#include <mosaic/exec/XIRAnalysis.h>

namespace mosaic::exec {
namespace {

constexpr uint64_t kFNVOffsetBasis = 1469598103934665603ULL;
constexpr uint64_t kFNVPrime = 1099511628211ULL;

void hashWord(uint64_t& hash, uint64_t value) noexcept {
    for (unsigned shift = 0; shift < 64; shift += 8) {
        hash ^= static_cast<uint8_t>((value >> shift) & 0xffU);
        hash *= kFNVPrime;
    }
}

[[nodiscard]] bool checkedAdd(size_t lhs, size_t rhs, size_t& result) noexcept {
    if (rhs > std::numeric_limits<size_t>::max() - lhs) return false;
    result = lhs + rhs;
    return true;
}

[[nodiscard]] bool hasUnsupportedControlFlow(
    std::span<const XIRInstruction> program) noexcept {
    for (const auto& instruction : program) {
        switch (static_cast<XIROpcode>(instruction.opcode)) {
            case XIROpcode::BranchIf:
            case XIROpcode::Halt:
                return true;
            default:
                break;
        }
    }
    return false;
}

void updateEffects(XECTracePlan& plan,
                   std::span<const XIRInstruction> program) noexcept {
    for (const auto& instruction : program) {
        switch (static_cast<XIROpcode>(instruction.opcode)) {
            case XIROpcode::Load64:
                plan.readsMemory = true;
                break;
            case XIROpcode::Store64:
                plan.readsMemory = true;
                plan.writesMemory = true;
                break;
            default:
                break;
        }
    }
}

void hashBlock(uint64_t& hash,
               const XECTraceSourceBlock& block) noexcept {
    hashWord(hash, block.key.guestAddress);
    hashWord(hash, block.key.generation);
    hashWord(hash, block.program.size());
    for (const auto& instruction : block.program) {
        hashWord(hash, instruction.opcode);
        hashWord(hash, instruction.destination);
        hashWord(hash, instruction.source0);
        hashWord(hash, instruction.source1);
        hashWord(hash, instruction.immediate);
    }
}

}  // namespace

XECTracePlanResult buildXECTracePlan(
    std::span<const XECTraceSourceBlock> blocks,
    XECTracePlanLimits limits) {
    XECTracePlanResult result;
    if (blocks.empty()) {
        result.error = XECTracePlanError::EmptyInput;
        result.diagnostic = "XEC trace planner requires at least one source block";
        return result;
    }
    if (limits.maxBlocks == 0 || blocks.size() > limits.maxBlocks) {
        result.error = XECTracePlanError::TooManyBlocks;
        result.diagnostic = "XEC trace exceeds the configured block limit";
        return result;
    }
    if (limits.maxInstructions == 0) {
        result.error = XECTracePlanError::TooManyInstructions;
        result.diagnostic = "XEC trace instruction limit is zero";
        return result;
    }

    size_t totalInstructions = 0;
    for (const auto& block : blocks) {
        size_t next = 0;
        if (!checkedAdd(totalInstructions, block.program.size(), next) ||
            next > limits.maxInstructions) {
            result.error = XECTracePlanError::TooManyInstructions;
            result.diagnostic = "XEC trace exceeds the configured instruction limit";
            return result;
        }
        totalInstructions = next;
    }

    try {
        result.plan.program.reserve(totalInstructions);
        result.plan.boundaries.reserve(blocks.size());
        std::unordered_set<uint64_t> visited;
        visited.reserve(blocks.size());

        uint64_t fingerprint = kFNVOffsetBasis;
        hashWord(fingerprint, blocks.size());

        for (size_t blockIndex = 0; blockIndex < blocks.size(); ++blockIndex) {
            const auto& block = blocks[blockIndex];
            if (block.program.empty() || !validateXIR(block.program).valid()) {
                result.plan = {};
                result.error = XECTracePlanError::InvalidBlock;
                result.diagnostic = "XEC trace contains an empty or structurally invalid XIR block";
                return result;
            }
            if (hasUnsupportedControlFlow(block.program)) {
                result.plan = {};
                result.error = XECTracePlanError::UnsupportedControlFlow;
                result.diagnostic =
                    "XEC trace tier currently accepts straight-line nonterminal blocks only";
                return result;
            }
            if (!visited.insert(block.key.guestAddress).second) {
                result.plan = {};
                result.error = XECTracePlanError::Cycle;
                result.diagnostic = "XEC trace contains a repeated guest address";
                return result;
            }

            if (blockIndex + 1 < blocks.size()) {
                const auto& nextBlock = blocks[blockIndex + 1];
                if (block.fallthroughGuestAddress == 0 ||
                    block.fallthroughGuestAddress != nextBlock.key.guestAddress) {
                    result.plan = {};
                    result.error = XECTracePlanError::UnprovenFallthrough;
                    result.diagnostic =
                        "XEC trace frontend did not prove the next guest fallthrough edge";
                    return result;
                }
            }

            const size_t offset = result.plan.program.size();
            result.plan.boundaries.push_back({
                .key = block.key,
                .instructionOffset = offset,
                .instructionCount = block.program.size(),
            });
            result.plan.program.insert(result.plan.program.end(),
                                       block.program.begin(), block.program.end());
            updateEffects(result.plan, block.program);
            hashBlock(fingerprint, block);
        }

        result.plan.fingerprint = fingerprint == 0 ? 1 : fingerprint;
        return result;
    } catch (const std::exception&) {
        result.plan = {};
        result.error = XECTracePlanError::AllocationFailure;
        result.diagnostic = "XEC trace planner could not allocate bounded trace metadata";
        return result;
    }
}

XECTracePlanResult buildXECTracePlanFromCache(
    std::span<const XECBlockKey> blocks,
    const XECTranslationCache& cache,
    XECTracePlanLimits limits) {
    if (blocks.empty()) {
        XECTracePlanResult result;
        result.error = XECTracePlanError::EmptyInput;
        result.diagnostic = "XEC cached trace planner requires at least one block key";
        return result;
    }
    if (limits.maxBlocks == 0 || blocks.size() > limits.maxBlocks) {
        XECTracePlanResult result;
        result.error = XECTracePlanError::TooManyBlocks;
        result.diagnostic = "XEC cached trace exceeds the configured block limit";
        return result;
    }

    try {
        std::vector<std::shared_ptr<const XIRTranslation>> translations;
        std::vector<XECTraceSourceBlock> sources;
        translations.reserve(blocks.size());
        sources.reserve(blocks.size());

        for (const auto key : blocks) {
            auto translation = cache.find(key);
            if (!translation) {
                XECTracePlanResult result;
                result.error = XECTracePlanError::MissingTranslation;
                result.diagnostic =
                    "XEC trace candidate references a translation generation not present in cache";
                return result;
            }

            sources.push_back({
                .key = key,
                .program = translation->instructions,
                .fallthroughGuestAddress = translation->metadata.fallthroughGuestAddress,
            });
            translations.push_back(std::move(translation));
        }

        return buildXECTracePlan(sources, limits);
    } catch (const std::exception&) {
        XECTracePlanResult result;
        result.error = XECTracePlanError::AllocationFailure;
        result.diagnostic = "XEC cached trace planner could not allocate bounded metadata";
        return result;
    }
}

}  // namespace mosaic::exec
