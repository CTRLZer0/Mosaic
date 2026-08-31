/*
 * Mosaic — XEC persistent execution arena
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECExecutionArena.h>

#include <algorithm>
#include <cstring>
#include <exception>
#include <mutex>

namespace mosaic::exec {

XECExecutionArena::XECExecutionArena(XECArenaLimits limits) : limits_(limits) {
    if (limits_.maxProgramInstructions == 0) limits_.maxProgramInstructions = 1;
    if (limits_.maxGuestMemoryBytes == 0) limits_.maxGuestMemoryBytes = 1;
    if (limits_.maxContexts == 0) limits_.maxContexts = 1;
}

void XECExecutionArena::advanceGeneration(uint64_t& generation) noexcept {
    ++generation;
    if (generation == 0) ++generation;
}

bool XECExecutionArena::rangeFits(size_t offset, size_t length, size_t total) noexcept {
    return offset <= total && length <= total - offset;
}

bool XECExecutionArena::configure(std::span<const XIRInstruction> program,
                                  size_t guestMemoryBytes,
                                  size_t contextCount,
                                  std::string& diagnostic) {
    diagnostic.clear();
    if (program.empty()) {
        diagnostic = "XEC arena requires a non-empty XIR program";
        return false;
    }
    if (program.size() > limits_.maxProgramInstructions) {
        diagnostic = "XIR program exceeds arena instruction limit";
        return false;
    }
    if (guestMemoryBytes > limits_.maxGuestMemoryBytes) {
        diagnostic = "guest memory exceeds arena limit";
        return false;
    }
    if (contextCount == 0 || contextCount > limits_.maxContexts) {
        diagnostic = "context count is outside arena limits";
        return false;
    }

    XECCompiledProgram compiled;
    if (!XECCompiler::compile(program, compiled, diagnostic)) return false;
    const XIRProgramProfile profile = analyzeXIR(program);

    std::vector<std::byte> memory;
    std::vector<XECMachineState> states;
    try {
        memory.resize(guestMemoryBytes);
        states.resize(contextCount);
    } catch (const std::exception&) {
        diagnostic = "failed to allocate XEC arena storage";
        return false;
    }

    std::unique_lock lock(mutex_);
    program_ = std::move(compiled);
    programProfile_ = profile;
    guestMemory_ = std::move(memory);
    states_ = std::move(states);
    advanceGeneration(programGeneration_);
    advanceGeneration(memoryGeneration_);
    advanceGeneration(stateGeneration_);
    return true;
}

bool XECExecutionArena::replaceProgram(std::span<const XIRInstruction> program,
                                       std::string& diagnostic) {
    diagnostic.clear();
    if (program.empty()) {
        diagnostic = "XEC arena requires a non-empty XIR program";
        return false;
    }
    if (program.size() > limits_.maxProgramInstructions) {
        diagnostic = "XIR program exceeds arena instruction limit";
        return false;
    }

    XECCompiledProgram compiled;
    if (!XECCompiler::compile(program, compiled, diagnostic)) return false;
    const XIRProgramProfile profile = analyzeXIR(program);

    std::unique_lock lock(mutex_);
    program_ = std::move(compiled);
    programProfile_ = profile;
    for (auto& state : states_) state = {};
    advanceGeneration(programGeneration_);
    advanceGeneration(stateGeneration_);
    return true;
}

bool XECExecutionArena::readGuestMemory(size_t offset,
                                        std::span<std::byte> destination) const {
    std::shared_lock lock(mutex_);
    if (!rangeFits(offset, destination.size(), guestMemory_.size())) return false;
    if (destination.empty()) return true;
    std::copy_n(guestMemory_.data() + offset, destination.size(), destination.data());
    return true;
}

bool XECExecutionArena::writeGuestMemory(size_t offset,
                                         std::span<const std::byte> source) {
    std::unique_lock lock(mutex_);
    if (!rangeFits(offset, source.size(), guestMemory_.size())) return false;
    if (source.empty()) return true;
    std::copy_n(source.data(), source.size(), guestMemory_.data() + offset);
    advanceGeneration(memoryGeneration_);
    return true;
}

bool XECExecutionArena::readState(size_t contextIndex, XECMachineState& output) const {
    std::shared_lock lock(mutex_);
    if (contextIndex >= states_.size()) return false;
    output = states_[contextIndex];
    return true;
}

bool XECExecutionArena::writeState(size_t contextIndex, const XECMachineState& state) {
    std::unique_lock lock(mutex_);
    if (contextIndex >= states_.size()) return false;
    states_[contextIndex] = state;
    advanceGeneration(stateGeneration_);
    return true;
}

bool XECExecutionArena::resetState(size_t contextIndex) {
    std::unique_lock lock(mutex_);
    if (contextIndex >= states_.size()) return false;
    states_[contextIndex] = {};
    advanceGeneration(stateGeneration_);
    return true;
}

XECExecutionResult XECExecutionArena::runCPU(size_t contextIndex,
                                             uint64_t instructionBudget) {
    std::unique_lock lock(mutex_);
    if (contextIndex >= states_.size()) {
        return {
            .status = XECStatus::BackendFailure,
            .steps = 0,
            .diagnostic = "XEC context index is out of range",
        };
    }
    if (program_.empty()) {
        return {
            .status = XECStatus::BackendFailure,
            .steps = states_[contextIndex].steps,
            .diagnostic = "XEC arena has no compiled program",
        };
    }

    const XECMachineState before = states_[contextIndex];
    auto result = cpuExecutor_.execute(program_, guestMemory_, states_[contextIndex], instructionBudget);
    const XECMachineState& after = states_[contextIndex];
    if (after.steps != before.steps && programProfile_.writesMemory())
        advanceGeneration(memoryGeneration_);
    if (std::memcmp(&before, &after, sizeof(after)) != 0)
        advanceGeneration(stateGeneration_);
    return result;
}

XECArenaSnapshot XECExecutionArena::snapshot() const {
    std::shared_lock lock(mutex_);
    return {
        .programInstructions = program_.instructions.size(),
        .guestMemoryBytes = guestMemory_.size(),
        .contextCount = states_.size(),
        .superinstructionCount = program_.superinstructionCount,
        .programWritesMemory = programProfile_.writesMemory(),
        .programGeneration = programGeneration_,
        .memoryGeneration = memoryGeneration_,
        .stateGeneration = stateGeneration_,
    };
}

}  // namespace mosaic::exec
