/*
 * Mosaic — XIR analysis and XEC policy tests
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECExecutionPolicy.h>

#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

using namespace mosaic::exec;

namespace {

XIRInstruction op(XIROpcode opcode,
                  uint32_t destination = 0,
                  uint32_t source0 = 0,
                  uint32_t source1 = 0,
                  uint64_t immediate = 0) {
    return {
        .opcode = static_cast<uint32_t>(opcode),
        .destination = destination,
        .source0 = source0,
        .source1 = source1,
        .immediate = immediate,
    };
}

}  // namespace

int main() {
    const std::array mixed = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 1),
        op(XIROpcode::Load64, 1, 0),
        op(XIROpcode::Add, 2, 0, 1),
        op(XIROpcode::Store64, 0, 0, 2),
        op(XIROpcode::CompareEqual, 0, 1, 2),
        op(XIROpcode::BranchIf, 0, 0, 0, 7),
        op(XIROpcode::Nop),
        op(XIROpcode::Halt),
    };

    const auto profile = analyzeXIR(mixed);
    assert(profile.instructionCount == mixed.size());
    assert(profile.arithmeticOps == 1);
    assert(profile.memoryReadOps == 1);
    assert(profile.memoryWriteOps == 1);
    assert(profile.predicateOps == 1);
    assert(profile.branchOps == 1);
    assert(profile.branchTargetCount == 1);
    assert(profile.terminalOps == 1);
    assert(profile.invalidOpcodes == 0);
    assert(profile.readsMemory());
    assert(profile.writesMemory());
    assert(profile.maximumStraightLineRun == 6);

    const auto storeEffects = effectsForInstruction(mixed[3]);
    assert(hasEffect(storeEffects, XIREffect::WritesMemory));
    assert(!hasEffect(storeEffects, XIREffect::ReadsMemory));

    XECExecutionPolicy policy;
    auto decision = policy.decide({
        .profile = profile,
        .readyContexts = 64,
        .executionCount = 10'000,
        .metalAvailable = false,
        .metalProgramResident = true,
    });
    assert(decision.tier == XECExecutionTier::CPU);
    assert(decision.reason == XECDecisionReason::MetalUnavailable);

    // The mixed program has 1/8 branch density. The default threshold is 1/8,
    // so equality remains eligible for a sufficiently large parallel batch.
    decision = policy.decide({
        .profile = profile,
        .readyContexts = 32,
        .executionCount = 1,
        .metalAvailable = true,
        .metalProgramResident = false,
    });
    assert(decision.tier == XECExecutionTier::Metal);
    assert(decision.reason == XECDecisionReason::ParallelBatch);

    const std::array branchHeavy = {
        op(XIROpcode::BranchIf, 0, 0, 0, 1),
        op(XIROpcode::BranchIf, 0, 0, 0, 2),
        op(XIROpcode::Halt),
    };
    decision = policy.decide({
        .profile = analyzeXIR(branchHeavy),
        .readyContexts = 128,
        .executionCount = 10'000,
        .metalAvailable = true,
        .metalProgramResident = true,
    });
    assert(decision.tier == XECExecutionTier::CPU);
    assert(decision.reason == XECDecisionReason::BranchHeavy);

    std::vector<XIRInstruction> hotArithmetic;
    hotArithmetic.reserve(65);
    for (size_t i = 0; i < 64; ++i)
        hotArithmetic.push_back(op(XIROpcode::Add, 0, 0, 1));
    hotArithmetic.push_back(op(XIROpcode::Halt));

    decision = policy.decide({
        .profile = analyzeXIR(hotArithmetic),
        .readyContexts = 1,
        .executionCount = 1'000,
        .metalAvailable = true,
        .metalProgramResident = true,
    });
    assert(decision.tier == XECExecutionTier::Metal);
    assert(decision.reason == XECDecisionReason::ResidentHotBlock);

    XIRProgramProfile malformed = analyzeXIR(hotArithmetic);
    malformed.invalidOpcodes = 1;
    decision = policy.decide({
        .profile = malformed,
        .readyContexts = 128,
        .executionCount = 10'000,
        .metalAvailable = true,
        .metalProgramResident = true,
    });
    assert(decision.tier == XECExecutionTier::CPU);
    assert(decision.reason == XECDecisionReason::InvalidOrTrappingInput);

    XECExecutionPolicy sanitized({
        .minimumMetalBatchContexts = 0,
        .minimumMetalProgramInstructions = 0,
        .minimumResidentHotBlockInstructions = 0,
        .minimumResidentHotBlockExecutions = 0,
        .maximumMetalBranchDensity = std::numeric_limits<double>::quiet_NaN(),
        .minimumResidentArithmeticIntensity = -3.0,
    });
    assert(sanitized.config().minimumMetalBatchContexts == 1);
    assert(sanitized.config().minimumMetalProgramInstructions == 1);
    assert(sanitized.config().minimumResidentHotBlockInstructions == 1);
    assert(sanitized.config().minimumResidentHotBlockExecutions == 1);
    assert(std::isfinite(sanitized.config().maximumMetalBranchDensity));
    assert(sanitized.config().minimumResidentArithmeticIntensity == 0.0);

    return 0;
}
