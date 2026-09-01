/*
 * Mosaic — Metal XEC function-stitching compiler tests
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/MetalStitchCompiler.h>

#include <array>
#include <cassert>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>

using namespace mosaic::exec;
using namespace mosaic::gpuexec;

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

bool waitUntilSettled(MetalStitchCompiler& compiler,
                      MetalStitchedHandle handle) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        const auto state = compiler.snapshot(handle).state;
        if (state != MetalStitchedState::Compiling) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return compiler.snapshot(handle).state != MetalStitchedState::Compiling;
}

}  // namespace

int main() {
    std::string diagnostic;
    auto compiler = createMetalStitchCompiler(8, diagnostic);
    if (!compiler) {
        std::cout << "Metal stitching unavailable: " << diagnostic << '\n';
        return 0;
    }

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
    const std::array differentShape = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 11),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 31),
        op(XIROpcode::Subtract, 2, 0, 1),
        op(XIROpcode::BitXor, 3, 2, 1),
    };

    MetalStitchedHandle firstHandle = 0;
    assert(compiler->prepare(first, firstHandle, diagnostic));
    assert(firstHandle != 0);
    const auto firstSnapshot = compiler->snapshot(firstHandle);
    assert(firstSnapshot.handle == firstHandle);
    assert(firstSnapshot.state == MetalStitchedState::Compiling ||
           firstSnapshot.state == MetalStitchedState::Ready);
    assert(firstSnapshot.instructionCount == first.size());
    assert(firstSnapshot.shapeHash != 0);
    assert(!firstSnapshot.readsMemory);
    assert(!firstSnapshot.writesMemory);

    // Operand data is deliberately not part of stitched-pipeline identity.
    MetalStitchedHandle sameShapeHandle = 0;
    assert(compiler->prepare(sameShapeDifferentOperands, sameShapeHandle, diagnostic));
    assert(sameShapeHandle == firstHandle);

    MetalStitchedHandle differentHandle = 0;
    assert(compiler->prepare(differentShape, differentHandle, diagnostic));
    assert(differentHandle != 0);
    assert(differentHandle != firstHandle);

    const std::array memoryShape = {
        op(XIROpcode::Load64, 0, 1, 0, 8),
        op(XIROpcode::BitAnd, 2, 0, 3),
        op(XIROpcode::Store64, 0, 1, 2, 16),
    };
    MetalStitchedHandle memoryHandle = 0;
    assert(compiler->prepare(memoryShape, memoryHandle, diagnostic));
    const auto memorySnapshot = compiler->snapshot(memoryHandle);
    assert(memorySnapshot.readsMemory);
    assert(memorySnapshot.writesMemory);

    const std::array branching = {
        op(XIROpcode::CompareEqual, 0, 0, 1),
        op(XIROpcode::BranchIf, 0, 0, 0, 0),
    };
    MetalStitchedHandle rejected = 0;
    assert(!compiler->prepare(branching, rejected, diagnostic));
    assert(rejected == 0);

    assert(!compiler->release(0));
    assert(!compiler->release(0xffff'ffff'ffff'ffffULL));

    // A compiling artifact remains protected against eviction. Once the
    // asynchronous pipeline settles, release() must actually reclaim the
    // compiler registry entry so a bounded session can reuse that capacity.
    assert(waitUntilSettled(*compiler, differentHandle));
    const auto settled = compiler->snapshot(differentHandle);
    assert(settled.state == MetalStitchedState::Ready ||
           settled.state == MetalStitchedState::Failed);
    assert(compiler->release(differentHandle));
    assert(compiler->snapshot(differentHandle).state == MetalStitchedState::Missing);
    assert(!compiler->release(differentHandle));

    // The shape cache is independent from pipeline residency: preparing the
    // released topology again must receive a fresh pipeline identity while
    // still being free to reuse the validated operand-independent shape.
    MetalStitchedHandle recreated = 0;
    assert(compiler->prepare(differentShape, recreated, diagnostic));
    assert(recreated != 0);
    assert(recreated != differentHandle);

    // nativePipeline() remains opportunistic for unrelated handles.
    if (compiler->snapshot(firstHandle).state == MetalStitchedState::Ready)
        assert(compiler->nativePipeline(firstHandle) != nullptr);

    return 0;
}
