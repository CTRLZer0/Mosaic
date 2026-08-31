/*
 * Mosaic — XEC stitch-plan tests
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECStitchPlan.h>

#include <array>
#include <cassert>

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
    const std::array first = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 11),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 31),
        op(XIROpcode::Add, 2, 0, 1),
        op(XIROpcode::BitXor, 3, 2, 1),
    };
    const std::array sameShapeDifferentOperands = {
        op(XIROpcode::MoveImmediate, 7, 0, 0, 0x1000),
        op(XIROpcode::MoveImmediate, 9, 0, 0, 0x2000),
        op(XIROpcode::Add, 10, 9, 7),
        op(XIROpcode::BitXor, 11, 10, 9),
    };

    const auto a = buildXECStitchPlan(first);
    const auto b = buildXECStitchPlan(sameShapeDifferentOperands);
    assert(a.succeeded());
    assert(b.succeeded());
    assert(a.plan.shapeHash != 0);
    assert(a.plan.shapeHash == b.plan.shapeHash);
    assert(a.plan.contentHash != b.plan.contentHash);
    assert(a.plan.descriptorBytes == first.size() * sizeof(XIRInstruction));
    assert(!a.plan.readsMemory);
    assert(!a.plan.writesMemory);
    assert(a.plan.steps.size() == first.size());
    assert(xecStitchPrimitiveName(a.plan.steps[2].primitive) == "mosaic_xec_stitch_add");

    const std::array differentShape = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 11),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 31),
        op(XIROpcode::Subtract, 2, 0, 1),
        op(XIROpcode::BitXor, 3, 2, 1),
    };
    const auto c = buildXECStitchPlan(differentShape);
    assert(c.succeeded());
    assert(c.plan.shapeHash != a.plan.shapeHash);

    const std::array memoryShape = {
        op(XIROpcode::Load64, 0, 1, 0, 8),
        op(XIROpcode::BitAnd, 2, 0, 3),
        op(XIROpcode::Store64, 0, 1, 2, 16),
    };
    const auto memory = buildXECStitchPlan(memoryShape);
    assert(memory.succeeded());
    assert(memory.plan.readsMemory);
    assert(memory.plan.writesMemory);

    const std::array branching = {
        op(XIROpcode::CompareEqual, 0, 0, 1),
        op(XIROpcode::BranchIf, 0, 0, 0, 0),
    };
    const auto branch = buildXECStitchPlan(branching);
    assert(!branch.succeeded());
    assert(branch.error == XECStitchPlanError::UnsupportedControlFlow);

    const auto tooSmall = buildXECStitchPlan(first, 2);
    assert(!tooSmall.succeeded());
    assert(tooSmall.error == XECStitchPlanError::TooLarge);
    return 0;
}
