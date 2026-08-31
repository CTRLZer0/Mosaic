/*
 * Mosaic — XEC persistent execution arena
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: owns persistent XIR, guest memory, and machine contexts shared by XEC
 * scheduling tiers. Access is synchronized and externally supplied sizes are
 * bounded before allocation.
 * Changelog:
 * - 2026-08-31: use XIR side-effect analysis for precise dirty generations.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <shared_mutex>
#include <span>
#include <string>
#include <vector>

#include <mosaic/exec/XECExecutor.h>
#include <mosaic/exec/XIRAnalysis.h>

namespace mosaic::exec {

struct XECArenaLimits {
    size_t maxProgramInstructions = 1'048'576;
    size_t maxGuestMemoryBytes = 256ULL * 1024ULL * 1024ULL;
    size_t maxContexts = 256;
};

struct XECArenaSnapshot {
    size_t programInstructions = 0;
    size_t guestMemoryBytes = 0;
    size_t contextCount = 0;
    uint32_t superinstructionCount = 0;
    bool programWritesMemory = false;
    uint64_t programGeneration = 0;
    uint64_t memoryGeneration = 0;
    uint64_t stateGeneration = 0;
};

class XECExecutionArena {
public:
    explicit XECExecutionArena(XECArenaLimits limits = {});

    XECExecutionArena(const XECExecutionArena&) = delete;
    XECExecutionArena& operator=(const XECExecutionArena&) = delete;

    [[nodiscard]] bool configure(std::span<const XIRInstruction> program,
                                 size_t guestMemoryBytes,
                                 size_t contextCount,
                                 std::string& diagnostic);

    [[nodiscard]] bool replaceProgram(std::span<const XIRInstruction> program,
                                      std::string& diagnostic);

    [[nodiscard]] bool readGuestMemory(size_t offset,
                                       std::span<std::byte> destination) const;
    [[nodiscard]] bool writeGuestMemory(size_t offset,
                                        std::span<const std::byte> source);

    [[nodiscard]] bool readState(size_t contextIndex, XECMachineState& output) const;
    [[nodiscard]] bool writeState(size_t contextIndex, const XECMachineState& state);
    [[nodiscard]] bool resetState(size_t contextIndex);

    [[nodiscard]] XECExecutionResult runCPU(size_t contextIndex,
                                            uint64_t instructionBudget);

    [[nodiscard]] XECArenaSnapshot snapshot() const;
    [[nodiscard]] XECArenaLimits limits() const noexcept { return limits_; }

private:
    static void advanceGeneration(uint64_t& generation) noexcept;
    [[nodiscard]] static bool rangeFits(size_t offset, size_t length, size_t total) noexcept;

    XECArenaLimits limits_;
    mutable std::shared_mutex mutex_;
    XECCompiledProgram program_;
    XIRProgramProfile programProfile_;
    std::vector<std::byte> guestMemory_;
    std::vector<XECMachineState> states_;
    XECCPUExecutor cpuExecutor_;
    uint64_t programGeneration_ = 1;
    uint64_t memoryGeneration_ = 1;
    uint64_t stateGeneration_ = 1;
};

}  // namespace mosaic::exec
