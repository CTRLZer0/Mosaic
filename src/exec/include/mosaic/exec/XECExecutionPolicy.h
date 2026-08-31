/*
 * Mosaic — XEC execution policy
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: deterministic backend-neutral tier selection for Mosaic XEC. The
 * policy consumes measured/static workload metadata and never calls Metal.
 * Changelog:
 * - 2026-08-31: initial CPU/Metal policy contract.
 */
#pragma once

#include <cstddef>
#include <cstdint>

#include <mosaic/exec/XIRAnalysis.h>

namespace mosaic::exec {

enum class XECExecutionTier : uint8_t {
    CPU = 0,
    Metal,
};

enum class XECDecisionReason : uint8_t {
    MetalUnavailable = 0,
    InvalidOrTrappingInput,
    BranchHeavy,
    SmallColdWorkload,
    ParallelBatch,
    ResidentHotBlock,
    CPUDefault,
};

struct XECExecutionPolicyConfig {
    size_t minimumMetalBatchContexts = 16;
    size_t minimumMetalProgramInstructions = 8;
    size_t minimumResidentHotBlockInstructions = 32;
    uint64_t minimumResidentHotBlockExecutions = 128;
    double maximumMetalBranchDensity = 0.125;
    double minimumResidentArithmeticIntensity = 1.5;
};

struct XECWorkloadObservation {
    XIRProgramProfile profile;
    size_t readyContexts = 1;
    uint64_t executionCount = 0;
    bool metalAvailable = false;
    bool metalProgramResident = false;
};

struct XECExecutionDecision {
    XECExecutionTier tier = XECExecutionTier::CPU;
    XECDecisionReason reason = XECDecisionReason::CPUDefault;
};

class XECExecutionPolicy {
public:
    explicit XECExecutionPolicy(XECExecutionPolicyConfig config = {});

    [[nodiscard]] XECExecutionDecision decide(
        const XECWorkloadObservation& observation) const noexcept;

    [[nodiscard]] const XECExecutionPolicyConfig& config() const noexcept {
        return config_;
    }

private:
    XECExecutionPolicyConfig config_;
};

}  // namespace mosaic::exec
