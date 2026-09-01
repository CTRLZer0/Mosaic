/*
 * Mosaic — Metal XEC execution backend
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Metal backend contract for Mosaic XEC. Portable XIR and machine state
 * live in mosaic::exec so CPU, DBT, AOT and Metal tiers share one ABI.
 * Changelog:
 * - 2026-09-01: expose operand-independent Metal function-stitching preparation.
 * - 2026-09-01: expose bounded per-session hot-block/code-cache residency.
 * - 2026-09-01: expose decomposed asynchronous submission timing metrics.
 * - 2026-09-01: expose explicit register-dataflow preparation.
 * - 2026-09-01: expose register-dataflow hot-block metadata.
 * - 2026-09-01: add asynchronous hot-block compilation and batched submission.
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
using HotBlockHandle = uint64_t;

struct Capabilities {
    bool available = false;
    bool runtimeMetalCompilation = false;
    bool asynchronousCompilation = false;
    bool sharedStorage = false;
    bool sharedEvents = false;
    bool batchedDispatch = false;
    bool hotBlockCompilation = false;
    bool registerDataflow = false;
    bool indirectCompute = false;
    bool dynamicFunctions = false;
    bool residencySets = false;
    uint32_t threadExecutionWidth = 0;
    std::string deviceName;
};

struct SessionDescriptor {
    size_t maxProgramInstructions = 0;
    size_t guestMemoryBytes = 0;
    size_t contextCount = 1;
    size_t maxInFlightBatches = 3;

    // Dynamic code caches must remain explicitly bounded. These limits cover
    // specialized execution artifacts retained by one session and are separate
    // from the guest's virtual JIT/code-cache byte budget.
    size_t maxHotBlocks = 1024;
    size_t maxResidentHotBlockInstructions = 1U << 20U;
};

struct SessionSnapshot {
    size_t programInstructions = 0;
    size_t guestMemoryBytes = 0;
    size_t contextCount = 0;
    size_t hotBlockCount = 0;
    size_t compilingHotBlockCount = 0;
    size_t inFlightBatches = 0;
    bool programWritesMemory = false;
    uint64_t programGeneration = 0;
    uint64_t memoryGeneration = 0;
    uint64_t stateGeneration = 0;
};

enum class HotBlockState : uint8_t {
    Missing = 0,
    Compiling,
    Ready,
    Failed,
};

struct HotBlockSnapshot {
    HotBlockHandle handle = 0;
    HotBlockState state = HotBlockState::Missing;
    size_t instructionCount = 0;
    bool readsMemory = false;
    bool writesMemory = false;
    bool dataflowParallel = false;
    uint32_t threadgroupWidth = 1;
    std::string diagnostic;
};

struct SubmissionTicket {
    uint64_t value = 0;
    size_t contextCount = 0;

    [[nodiscard]] explicit operator bool() const noexcept { return value != 0; }
};

/// Timing decomposition for a completed asynchronous submission. Metal's GPU
/// timestamps are filled from MTLCommandBuffer completion data; host submission
/// and end-to-end values use the same mach-time domain. Values remain zero when
/// a platform cannot provide the corresponding measurement.
struct SubmissionMetrics {
    uint64_t endToEndNanoseconds = 0;
    uint64_t submissionNanoseconds = 0;
    uint64_t queueNanoseconds = 0;
    uint64_t gpuNanoseconds = 0;
    size_t submittedContexts = 0;
    size_t dispatchCapacity = 0;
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

    /// Legacy correctness path. This may block and remains available while the
    /// asynchronous XEC path is validated.
    [[nodiscard]] virtual RunResult run(size_t contextIndex,
                                        uint64_t instructionBudget) = 0;

    /// Compiles a straight-line block into a direct one-context-per-thread
    /// Metal kernel. This is the general high-throughput batch path.
    [[nodiscard]] virtual bool prepareHotBlock(std::span<const MicroOp>,
                                               HotBlockHandle&,
                                               std::string& diagnostic) {
        diagnostic = "Metal hot-block compilation is unavailable";
        return false;
    }

    /// Compiles a register-only XIR superblock into dependency waves. One guest
    /// context maps to one GPU threadgroup; independent instructions inside a
    /// wave execute on separate lanes. This remains explicit so policy can
    /// benchmark it independently from the normal batch path.
    [[nodiscard]] virtual bool prepareRegisterDataflowBlock(std::span<const MicroOp>,
                                                            HotBlockHandle&,
                                                            std::string& diagnostic) {
        diagnostic = "Metal register-dataflow compilation is unavailable";
        return false;
    }

    /// Compiles only the operand-independent opcode topology through Metal
    /// function stitching. Registers and immediates remain in a per-block XIR
    /// descriptor buffer, allowing one stitched pipeline shape to serve many
    /// dynamic blocks without recompiling full MSL source.
    [[nodiscard]] virtual bool prepareStitchedBlock(std::span<const MicroOp>,
                                                    HotBlockHandle&,
                                                    std::string& diagnostic) {
        diagnostic = "Metal function-stitching compilation is unavailable";
        return false;
    }

    [[nodiscard]] virtual HotBlockSnapshot hotBlockSnapshot(HotBlockHandle handle) const {
        return {.handle = handle};
    }

    /// Submits one compiled hot block for one or more independent contexts. The
    /// session selects the pre-encoded ICB geometry associated with the block.
    /// The call never waits for GPU completion.
    [[nodiscard]] virtual bool submitHotBlock(HotBlockHandle,
                                              std::span<const uint32_t>,
                                              SubmissionTicket& ticket,
                                              std::string& diagnostic) {
        ticket = {};
        diagnostic = "Metal hot-block batch submission is unavailable";
        return false;
    }

    [[nodiscard]] virtual bool submissionComplete(SubmissionTicket) const {
        return false;
    }

    [[nodiscard]] virtual bool submissionDiagnostic(SubmissionTicket,
                                                     std::string& diagnostic) const {
        diagnostic = "Metal hot-block batch submission is unavailable";
        return false;
    }

    [[nodiscard]] virtual bool submissionMetrics(SubmissionTicket,
                                                  SubmissionMetrics& metrics) const {
        metrics = {};
        return false;
    }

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
