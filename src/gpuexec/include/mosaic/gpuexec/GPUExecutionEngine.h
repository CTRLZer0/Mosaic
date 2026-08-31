/*
 * Mosaic — Metal XEC execution backend
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Metal backend contract for Mosaic XEC. Portable XIR and machine state
 * live in mosaic::exec so CPU, DBT, AOT and Metal tiers share one ABI.
 * Changelog:
 * - 2026-08-31: add persistent Metal execution sessions.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

#include <mosaic/exec/XIR.h>

namespace mosaic::gpuexec {

using Opcode = exec::XIROpcode;
using MicroOp = exec::XIRInstruction;
using ExecutionStatus = exec::XECStatus;
using MachineState = exec::XECMachineState;
using RunRequest = exec::XECExecutionRequest;
using RunResult = exec::XECExecutionResult;

struct Capabilities {
    bool available = false;
    bool runtimeMetalCompilation = false;
    bool sharedStorage = false;
    bool indirectCompute = false;
    bool dynamicFunctions = false;
    uint32_t threadExecutionWidth = 0;
    std::string deviceName;
};

struct SessionDescriptor {
    size_t maxProgramInstructions = 0;
    size_t guestMemoryBytes = 0;
    size_t contextCount = 1;
};

struct SessionSnapshot {
    size_t programInstructions = 0;
    size_t guestMemoryBytes = 0;
    size_t contextCount = 0;
    bool programWritesMemory = false;
    uint64_t programGeneration = 0;
    uint64_t memoryGeneration = 0;
    uint64_t stateGeneration = 0;
};

class GPUExecutionSession {
public:
    virtual ~GPUExecutionSession() = default;

    [[nodiscard]] virtual bool setProgram(std::span<const MicroOp> program,
                                          std::string& diagnostic) = 0;
    [[nodiscard]] virtual bool writeMemory(size_t offset,
                                           std::span<const std::byte> source) = 0;
    [[nodiscard]] virtual bool readMemory(size_t offset,
                                          std::span<std::byte> destination) const = 0;
    [[nodiscard]] virtual bool writeState(size_t contextIndex,
                                          const MachineState& state) = 0;
    [[nodiscard]] virtual bool readState(size_t contextIndex,
                                         MachineState& state) const = 0;
    [[nodiscard]] virtual bool resetState(size_t contextIndex) = 0;
    [[nodiscard]] virtual RunResult run(size_t contextIndex,
                                        uint64_t instructionBudget) = 0;
    [[nodiscard]] virtual SessionSnapshot snapshot() const = 0;
};

[[nodiscard]] std::unique_ptr<GPUExecutionSession> createGPUExecutionSession(
    const SessionDescriptor& descriptor,
    std::string& diagnostic);

class GPUExecutionEngine {
public:
    virtual ~GPUExecutionEngine() = default;

    [[nodiscard]] virtual Capabilities capabilities() const = 0;
    [[nodiscard]] virtual RunResult run(const RunRequest& request) = 0;

    [[nodiscard]] std::unique_ptr<GPUExecutionSession> createSession(
        const SessionDescriptor& descriptor,
        std::string& diagnostic) const {
        return createGPUExecutionSession(descriptor, diagnostic);
    }

    [[nodiscard]] static std::unique_ptr<GPUExecutionEngine> create();
};

}  // namespace mosaic::gpuexec
