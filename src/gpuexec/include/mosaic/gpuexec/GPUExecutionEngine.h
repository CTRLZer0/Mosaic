/*
 * Mosaic — GPU dynamic execution engine
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: portable IR and execution contract for entitlement-free GPU-backed
 * dynamic code execution. The engine never creates CPU executable pages.
 * Changelog:
 * - 2026-08-31: initial experimental Metal execution contract.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace mosaic::gpuexec {

enum class Opcode : uint32_t {
    Nop = 0,
    MoveImmediate,
    Move,
    Add,
    Subtract,
    BitAnd,
    BitOr,
    BitXor,
    ShiftLeft,
    ShiftRight,
    Load64,
    Store64,
    CompareEqual,
    BranchIf,
    Halt,
};

// Deliberately POD: this structure is consumed directly by Metal kernels.
struct MicroOp {
    uint32_t opcode = 0;
    uint32_t destination = 0;
    uint32_t source0 = 0;
    uint32_t source1 = 0;
    uint64_t immediate = 0;
};

static_assert(sizeof(MicroOp) == 24, "GPU IR ABI changed");
static_assert(alignof(MicroOp) == 8, "GPU IR alignment changed");

enum class ExecutionStatus : uint32_t {
    Running = 0,
    Halted,
    BudgetExhausted,
    InvalidOpcode,
    InvalidRegister,
    InvalidMemoryAccess,
    InvalidBranchTarget,
    BackendUnavailable,
    BackendFailure,
};

// Mirrors the Metal-side state layout. Keep scalar widths explicit.
struct MachineState {
    uint64_t registers[32] = {};
    uint64_t programCounter = 0;
    uint64_t steps = 0;
    uint32_t predicate = 0;
    uint32_t status = static_cast<uint32_t>(ExecutionStatus::Running);
};

static_assert(sizeof(MachineState) == 280, "GPU machine-state ABI changed");
static_assert(alignof(MachineState) == 8, "GPU machine-state alignment changed");

struct Capabilities {
    bool available = false;
    bool runtimeMetalCompilation = false;
    bool sharedStorage = false;
    bool indirectCompute = false;
    bool dynamicFunctions = false;
    uint32_t threadExecutionWidth = 0;
    std::string deviceName;
};

struct RunRequest {
    std::span<const MicroOp> program;
    std::span<std::byte> memory;
    MachineState* state = nullptr;
    uint64_t instructionBudget = 100'000;
};

struct RunResult {
    ExecutionStatus status = ExecutionStatus::BackendUnavailable;
    uint64_t steps = 0;
    std::string diagnostic;

    [[nodiscard]] bool completed() const noexcept {
        return status == ExecutionStatus::Halted;
    }
};

class GPUExecutionEngine {
public:
    virtual ~GPUExecutionEngine() = default;

    [[nodiscard]] virtual Capabilities capabilities() const = 0;
    [[nodiscard]] virtual RunResult run(const RunRequest& request) = 0;

    // Returns a platform implementation when Metal compute is usable. The
    // returned object can still report unavailable if initialization failed.
    [[nodiscard]] static std::unique_ptr<GPUExecutionEngine> create();
};

}  // namespace mosaic::gpuexec
