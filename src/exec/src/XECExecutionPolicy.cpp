/*
 * Mosaic — XEC execution policy
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECExecutionPolicy.h>

#include <algorithm>
#include <cmath>

namespace mosaic::exec {
namespace {

[[nodiscard]] double finiteOr(double value, double fallback) noexcept {
    return std::isfinite(value) ? value : fallback;
}

}  // namespace

XECExecutionPolicy::XECExecutionPolicy(XECExecutionPolicyConfig config) : config_(config) {
    config_.minimumMetalBatchContexts = std::max<size_t>(config_.minimumMetalBatchContexts, 1);
    config_.minimumMetalProgramInstructions =
        std::max<size_t>(config_.minimumMetalProgramInstructions, 1);
    config_.minimumResidentHotBlockInstructions =
        std::max<size_t>(config_.minimumResidentHotBlockInstructions, 1);
    config_.minimumResidentHotBlockExecutions =
        std::max<uint64_t>(config_.minimumResidentHotBlockExecutions, 1);

    config_.maximumMetalBranchDensity = std::clamp(
        finiteOr(config_.maximumMetalBranchDensity, 0.125), 0.0, 1.0);
    config_.minimumResidentArithmeticIntensity = std::max(
        finiteOr(config_.minimumResidentArithmeticIntensity, 1.5), 0.0);
}

XECExecutionDecision XECExecutionPolicy::decide(
    const XECWorkloadObservation& observation) const noexcept {
    if (!observation.metalAvailable) {
        return {XECExecutionTier::CPU, XECDecisionReason::MetalUnavailable};
    }

    if (observation.profile.invalidOpcodes != 0) {
        // Keep malformed/unreachable-code diagnostics on the cheap CPU path.
        // A frontend can still reject the block before reaching this policy.
        return {XECExecutionTier::CPU, XECDecisionReason::InvalidOrTrappingInput};
    }

    if (observation.profile.branchDensity() > config_.maximumMetalBranchDensity) {
        return {XECExecutionTier::CPU, XECDecisionReason::BranchHeavy};
    }

    if (observation.readyContexts >= config_.minimumMetalBatchContexts &&
        observation.profile.instructionCount >= config_.minimumMetalProgramInstructions) {
        return {XECExecutionTier::Metal, XECDecisionReason::ParallelBatch};
    }

    if (observation.metalProgramResident &&
        observation.executionCount >= config_.minimumResidentHotBlockExecutions &&
        observation.profile.instructionCount >= config_.minimumResidentHotBlockInstructions &&
        observation.profile.arithmeticIntensity() >= config_.minimumResidentArithmeticIntensity) {
        return {XECExecutionTier::Metal, XECDecisionReason::ResidentHotBlock};
    }

    if (observation.profile.instructionCount < config_.minimumMetalProgramInstructions &&
        observation.executionCount < config_.minimumResidentHotBlockExecutions) {
        return {XECExecutionTier::CPU, XECDecisionReason::SmallColdWorkload};
    }

    return {XECExecutionTier::CPU, XECDecisionReason::CPUDefault};
}

}  // namespace mosaic::exec
