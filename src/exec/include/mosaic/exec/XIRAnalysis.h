/*
 * Mosaic — XIR analysis
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validation, side-effect, operand-access and workload analysis for
 * XIR. Backend-neutral instruction semantics feed frontend validation, register
 * liveness, dataflow scheduling, cache invalidation, profiling and tier choice.
 * Changelog:
 * - 2026-09-01: centralize artifact-domain derivation from canonical XIR hashes.
 * - 2026-09-01: centralize stable XIR content hashing for translation and
 *   backend-artifact identity.
 * - 2026-09-01: centralize opcode register/predicate access semantics for
 *   validation, liveness and dataflow consumers.
 * - 2026-08-31: add structural XIR validation at frontend boundaries.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <mosaic/exec/XIR.h>

namespace mosaic::exec {

enum class XIREffect : uint32_t {
    None = 0,
    ReadsRegisters = 1U << 0U,
    WritesRegisters = 1U << 1U,
    ReadsMemory = 1U << 2U,
    WritesMemory = 1U << 3U,
    ControlFlow = 1U << 4U,
    Terminal = 1U << 5U,
    Predicate = 1U << 6U,
    MayTrap = 1U << 7U,
};

[[nodiscard]] constexpr XIREffect operator|(XIREffect lhs, XIREffect rhs) noexcept {
    return static_cast<XIREffect>(static_cast<uint32_t>(lhs) | static_cast<uint32_t>(rhs));
}

[[nodiscard]] constexpr XIREffect operator&(XIREffect lhs, XIREffect rhs) noexcept {
    return static_cast<XIREffect>(static_cast<uint32_t>(lhs) & static_cast<uint32_t>(rhs));
}

[[nodiscard]] constexpr bool hasEffect(XIREffect value, XIREffect effect) noexcept {
    return static_cast<uint32_t>(value & effect) != 0;
}

/// Canonical register/predicate operand semantics for one XIR instruction.
/// Register masks are valid only when `validRegisters` is true. Keeping this in
/// one place prevents validation, liveness and dataflow scheduling from drifting
/// as the XIR opcode set evolves.
struct XIRInstructionAccess {
    uint32_t readRegisterMask = 0;
    uint32_t writeRegisterMask = 0;
    bool readsPredicate = false;
    bool writesPredicate = false;
    bool dataflowEligible = false;
    bool validOpcode = true;
    bool validRegisters = true;
};

[[nodiscard]] XIRInstructionAccess xirInstructionAccess(
    const XIRInstruction& instruction) noexcept;

/// Stable FNV-1a content identity over the canonical serialized XIR fields.
/// Hash equality is only a lookup hint; callers that require identity must still
/// perform structural comparison.
[[nodiscard]] uint64_t hashXIRContent(
    std::span<const XIRInstruction> program) noexcept;

/// Derives a stable non-zero artifact key from an already canonical XIR content
/// hash and a backend/model domain tag. This keeps cache namespaces separated
/// without each compiler reimplementing FNV mixing. It remains a lookup hint,
/// never a substitute for structural identity when correctness depends on it.
[[nodiscard]] uint64_t deriveXIRArtifactHash(uint64_t contentHash,
                                             uint64_t domainTag) noexcept;

enum class XIRValidationError : uint8_t {
    None = 0,
    EmptyProgram,
    InvalidOpcode,
    InvalidRegister,
    InvalidBranchTarget,
};

struct XIRValidationResult {
    XIRValidationError error = XIRValidationError::None;
    size_t instructionIndex = 0;

    [[nodiscard]] bool valid() const noexcept {
        return error == XIRValidationError::None;
    }
};

struct XIRProgramProfile {
    size_t instructionCount = 0;
    size_t arithmeticOps = 0;
    size_t memoryReadOps = 0;
    size_t memoryWriteOps = 0;
    size_t predicateOps = 0;
    size_t branchOps = 0;
    size_t branchTargetCount = 0;
    size_t terminalOps = 0;
    size_t invalidOpcodes = 0;
    size_t maximumStraightLineRun = 0;
    XIREffect aggregateEffects = XIREffect::None;

    [[nodiscard]] bool readsMemory() const noexcept {
        return hasEffect(aggregateEffects, XIREffect::ReadsMemory);
    }

    [[nodiscard]] bool writesMemory() const noexcept {
        return hasEffect(aggregateEffects, XIREffect::WritesMemory);
    }

    [[nodiscard]] double branchDensity() const noexcept {
        return instructionCount == 0
            ? 0.0
            : static_cast<double>(branchOps) / static_cast<double>(instructionCount);
    }

    [[nodiscard]] double arithmeticIntensity() const noexcept {
        const size_t memoryOps = memoryReadOps + memoryWriteOps;
        return memoryOps == 0
            ? static_cast<double>(arithmeticOps)
            : static_cast<double>(arithmeticOps) / static_cast<double>(memoryOps);
    }
};

[[nodiscard]] XIRValidationResult validateXIR(
    std::span<const XIRInstruction> program) noexcept;
[[nodiscard]] XIREffect effectsForInstruction(const XIRInstruction& instruction) noexcept;
[[nodiscard]] XIRProgramProfile analyzeXIR(std::span<const XIRInstruction> program);

}  // namespace mosaic::exec
