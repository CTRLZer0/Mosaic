/*
 * Mosaic — XIR dataflow scheduling
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XIRDataflow.h>

#include <mosaic/exec/XIRAnalysis.h>

#include <algorithm>
#include <array>
#include <exception>
#include <limits>

namespace mosaic::exec {
namespace {

constexpr int64_t kNoWave = -1;

struct RegisterAccess {
    std::array<uint32_t, 2> reads{};
    std::array<uint32_t, 1> writes{};
    size_t readCount = 0;
    size_t writeCount = 0;
    bool writesPredicate = false;
};

[[nodiscard]] bool supportedOpcode(XIROpcode opcode) noexcept {
    switch (opcode) {
        case XIROpcode::Nop:
        case XIROpcode::MoveImmediate:
        case XIROpcode::Move:
        case XIROpcode::Add:
        case XIROpcode::Subtract:
        case XIROpcode::BitAnd:
        case XIROpcode::BitOr:
        case XIROpcode::BitXor:
        case XIROpcode::ShiftLeft:
        case XIROpcode::ShiftRight:
        case XIROpcode::CompareEqual:
            return true;
        case XIROpcode::Load64:
        case XIROpcode::Store64:
        case XIROpcode::BranchIf:
        case XIROpcode::Halt:
            return false;
    }
    return false;
}

[[nodiscard]] RegisterAccess accessFor(const XIRInstruction& instruction) noexcept {
    RegisterAccess access;
    switch (static_cast<XIROpcode>(instruction.opcode)) {
        case XIROpcode::Nop:
            break;
        case XIROpcode::MoveImmediate:
            access.writes[0] = instruction.destination;
            access.writeCount = 1;
            break;
        case XIROpcode::Move:
            access.reads[0] = instruction.source0;
            access.readCount = 1;
            access.writes[0] = instruction.destination;
            access.writeCount = 1;
            break;
        case XIROpcode::Add:
        case XIROpcode::Subtract:
        case XIROpcode::BitAnd:
        case XIROpcode::BitOr:
        case XIROpcode::BitXor:
        case XIROpcode::ShiftLeft:
        case XIROpcode::ShiftRight:
            access.reads[0] = instruction.source0;
            access.reads[1] = instruction.source1;
            access.readCount = 2;
            access.writes[0] = instruction.destination;
            access.writeCount = 1;
            break;
        case XIROpcode::CompareEqual:
            access.reads[0] = instruction.source0;
            access.reads[1] = instruction.source1;
            access.readCount = 2;
            access.writesPredicate = true;
            break;
        case XIROpcode::Load64:
        case XIROpcode::Store64:
        case XIROpcode::BranchIf:
        case XIROpcode::Halt:
            break;
    }
    return access;
}

void dependAfter(int64_t priorWave, uint32_t& wave) noexcept {
    if (priorWave < 0) return;
    const auto candidate = static_cast<uint64_t>(priorWave) + 1;
    wave = static_cast<uint32_t>(std::max<uint64_t>(wave, candidate));
}

}  // namespace

XIRDataflowBuildResult buildRegisterDataflowPlan(
    std::span<const XIRInstruction> program) {
    XIRDataflowBuildResult result;

    const auto validation = validateXIR(program);
    if (!validation.valid()) {
        result.error = XIRDataflowError::InvalidXIR;
        result.diagnostic = "register dataflow scheduling requires structurally valid XIR";
        return result;
    }

    for (const auto& instruction : program) {
        if (!supportedOpcode(static_cast<XIROpcode>(instruction.opcode))) {
            result.error = XIRDataflowError::UnsupportedSideEffect;
            result.diagnostic = "register dataflow scheduling rejects memory/control-flow/terminal XIR";
            return result;
        }
    }

    std::array<int64_t, 32> lastRegisterWrite;
    std::array<int64_t, 32> lastRegisterRead;
    lastRegisterWrite.fill(kNoWave);
    lastRegisterRead.fill(kNoWave);
    int64_t lastPredicateWrite = kNoWave;

    try {
        result.plan.instructionCount = program.size();
        result.plan.waveByInstruction.resize(program.size());

        uint32_t maximumWave = 0;
        for (size_t index = 0; index < program.size(); ++index) {
            const auto access = accessFor(program[index]);
            uint32_t wave = 0;

            for (size_t readIndex = 0; readIndex < access.readCount; ++readIndex)
                dependAfter(lastRegisterWrite[access.reads[readIndex]], wave);

            for (size_t writeIndex = 0; writeIndex < access.writeCount; ++writeIndex) {
                const uint32_t reg = access.writes[writeIndex];
                dependAfter(lastRegisterWrite[reg], wave);
                dependAfter(lastRegisterRead[reg], wave);
            }

            if (access.writesPredicate) {
                dependAfter(lastPredicateWrite, wave);
                result.plan.writesPredicate = true;
            }

            result.plan.waveByInstruction[index] = wave;
            maximumWave = std::max(maximumWave, wave);

            for (size_t readIndex = 0; readIndex < access.readCount; ++readIndex) {
                const uint32_t reg = access.reads[readIndex];
                lastRegisterRead[reg] = std::max<int64_t>(lastRegisterRead[reg], wave);
            }
            for (size_t writeIndex = 0; writeIndex < access.writeCount; ++writeIndex) {
                const uint32_t reg = access.writes[writeIndex];
                lastRegisterWrite[reg] = wave;
                lastRegisterRead[reg] = kNoWave;
            }
            if (access.writesPredicate) lastPredicateWrite = wave;
        }

        result.plan.waves.resize(static_cast<size_t>(maximumWave) + 1);
        for (size_t index = 0; index < result.plan.waveByInstruction.size(); ++index) {
            const uint32_t wave = result.plan.waveByInstruction[index];
            result.plan.waves[wave].instructionIndices.push_back(static_cast<uint32_t>(index));
        }
        for (const auto& wave : result.plan.waves)
            result.plan.maximumParallelWidth = std::max(
                result.plan.maximumParallelWidth, wave.instructionIndices.size());
    } catch (const std::exception&) {
        result.error = XIRDataflowError::EmptyPlan;
        result.plan = {};
        result.diagnostic = "failed to allocate XIR dataflow schedule";
        return result;
    }

    if (result.plan.waves.empty()) {
        result.error = XIRDataflowError::EmptyPlan;
        result.diagnostic = "XIR dataflow scheduler produced no waves";
    }
    return result;
}

}  // namespace mosaic::exec
