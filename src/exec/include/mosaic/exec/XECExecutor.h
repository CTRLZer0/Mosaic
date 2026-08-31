/*
 * Mosaic — XEC CPU execution tier
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validates and executes XIR with statically compiled CPU primitives
 * and bounded superinstructions. No runtime CPU machine code is generated.
 * Changelog:
 * - 2026-08-31: attach backend-neutral XIR workload profile to compiled objects.
 */
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <mosaic/exec/XIRAnalysis.h>

namespace mosaic::exec {

enum class XECDispatchKind : uint8_t {
    Scalar = 0,
    MovePairAdd,
    LoadAddStore,
};

struct XECCompiledProgram {
    std::vector<XIRInstruction> instructions;
    std::vector<XECDispatchKind> dispatchByPC;
    XIRProgramProfile profile;
    uint32_t superinstructionCount = 0;

    [[nodiscard]] bool empty() const noexcept { return instructions.empty(); }
};

class XECCompiler {
public:
    [[nodiscard]] static bool compile(std::span<const XIRInstruction> source,
                                      XECCompiledProgram& output,
                                      std::string& diagnostic);
};

class XECCPUExecutor {
public:
    [[nodiscard]] XECExecutionResult execute(const XECCompiledProgram& program,
                                             std::span<std::byte> memory,
                                             XECMachineState& state,
                                             uint64_t instructionBudget) const;
};

}  // namespace mosaic::exec
