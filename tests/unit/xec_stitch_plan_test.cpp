/*
 * Mosaic — XEC stitch-plan tests
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECStitchCache.h>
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

    // Primitive names are an internal ABI shared with MetalStitchCompiler.mm.
    // Pin the easily-confused Move spelling so planner/compiler drift fails in
    // portable CI before reaching asynchronous Metal compilation.
    const std::array moveBlock = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 7),
        op(XIROpcode::Move, 1, 0),
    };
    const auto movePlan = buildXECStitchPlan(moveBlock);
    assert(movePlan.succeeded());
    assert(movePlan.plan.steps.size() == 2);
    assert(xecStitchPrimitiveName(movePlan.plan.steps[1].primitive) ==
           "mosaic_xec_stitch_move");
    for (size_t index = 0; index < movePlan.plan.steps.size(); ++index)
        assert(movePlan.plan.steps[index].instructionIndex == index);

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

    // Operand changes do not create a new shape entry. This is the central
    // contract required to amortize Metal stitching over many dynamic blocks.
    XECStitchShapeCache cache(2);
    bool hit = false;
    const auto shapeA = cache.acquire(a.plan, hit);
    assert(shapeA != nullptr);
    assert(!hit);
    const auto shapeB = cache.acquire(b.plan, hit);
    assert(shapeB != nullptr);
    assert(hit);
    assert(shapeA == shapeB);
    assert(xecStitchShapeEquivalent(*shapeA, b.plan));

    const auto shapeC = cache.acquire(c.plan, hit);
    assert(shapeC != nullptr);
    assert(!hit);
    assert(shapeC != shapeA);

    // Refresh A, then insert a third shape. C is now the least-recently used
    // resident entry and must be evicted without invalidating held shared refs.
    const auto refreshedA = cache.acquire(a.plan, hit);
    assert(hit);
    assert(refreshedA == shapeA);
    const auto memoryShapeCached = cache.acquire(memory.plan, hit);
    assert(memoryShapeCached != nullptr);
    assert(!hit);
    const auto afterEviction = cache.stats();
    assert(afterEviction.capacity == 2);
    assert(afterEviction.residentShapes == 2);
    assert(afterEviction.hits == 2);
    assert(afterEviction.misses == 3);
    assert(afterEviction.evictions == 1);

    const auto shapeCAgain = cache.acquire(c.plan, hit);
    assert(shapeCAgain != nullptr);
    assert(!hit);
    assert(shapeCAgain != shapeC);

    // A 64-bit hash is an accelerator, never a correctness identity. Force an
    // artificial collision and verify that topology comparison keeps entries
    // distinct instead of reusing the wrong future Metal graph.
    XECStitchShapeCache collisionCache(4);
    auto forcedCollision = c.plan;
    forcedCollision.shapeHash = a.plan.shapeHash;
    const auto collisionA = collisionCache.acquire(a.plan, hit);
    assert(collisionA != nullptr && !hit);
    const auto collisionC = collisionCache.acquire(forcedCollision, hit);
    assert(collisionC != nullptr && !hit);
    assert(collisionA != collisionC);
    const auto collisionStats = collisionCache.stats();
    assert(collisionStats.hashCollisions == 1);
    assert(collisionStats.residentShapes == 2);

    // Capacity zero is a valid way to disable residency while retaining shape
    // validation and construction semantics.
    XECStitchShapeCache uncached(0);
    const auto transientA = uncached.acquire(a.plan, hit);
    assert(transientA != nullptr && !hit);
    const auto transientB = uncached.acquire(b.plan, hit);
    assert(transientB != nullptr && !hit);
    assert(transientA != transientB);
    assert(uncached.stats().residentShapes == 0);

    XECStitchPlan malformed;
    malformed.shapeHash = 1;
    malformed.descriptorBytes = sizeof(XIRInstruction);
    assert(cache.acquire(malformed, hit) == nullptr);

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
