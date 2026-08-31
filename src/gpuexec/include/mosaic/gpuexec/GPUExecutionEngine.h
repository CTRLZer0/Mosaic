/*
 * Mosaic — Metal XEC execution backend
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Metal backend contract for Mosaic XEC. Portable XIR and machine state
 * live in mosaic::exec so CPU, DBT, AOT and Metal tiers share one ABI.
 * Changelog:
 * - 2026-08-31: reuse common XIR/XEC execution contract.
 */
#pragma once

#include <cstdint>
#include <memory>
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

class GPUExecutionEngine {
public:
    virtual ~GPUExecutionEngine() = default;

    [[nodiscard]] virtual Capabilities capabilities() const = 0;
    [[nodiscard]] virtual RunResult run(const RunRequest& request) = 0;

    [[nodiscard]] static std::unique_ptr<GPUExecutionEngine> create();
};

}  // namespace mosaic::gpuexec
