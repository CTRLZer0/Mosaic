/*
 * Mosaic — XIR register usage contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XIRRegisterUsage.h>

#include <array>
#include <cassert>
#include <cstdint>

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
    const std::array program = {
        // r0 is defined locally, so it is not live-in.
        op(XIROpcode::MoveImmediate, 0, 0, 0, 10),
        // r1 is read before any local definition and must be loaded.
        op(XIROpcode::Add, 2, 0, 1),
        // r2 is already defined by the previous instruction.
        op(XIROpcode::BitXor, 3, 2, 1),
        op(XIROpcode::CompareEqual, 0, 3, 4),
    };

    const auto usage = analyzeXIRRegisterUsage(program);
    assert(!usage.needsRegisterInput(0));
    assert(usage.needsRegisterInput(1));
    assert(usage.needsRegisterInput(4));
    assert(!usage.needsRegisterInput(2));
    assert(usage.writesRegister(0));
    assert(usage.writesRegister(2));
    assert(usage.writesRegister(3));
    assert(!usage.writesRegister(1));
    assert(usage.writesPredicate);
    assert(!usage.readsPredicate);
    assert(!usage.predicateLiveIn);

    const std::array branch = {
        op(XIROpcode::BranchIf, 0, 0, 0, 0),
    };
    const auto predicateUsage = analyzeXIRRegisterUsage(branch);
    assert(predicateUsage.readsPredicate);
    assert(predicateUsage.predicateLiveIn);
    assert(!predicateUsage.writesPredicate);

    const std::array predicateDefined = {
        op(XIROpcode::CompareEqual, 0, 0, 1),
        op(XIROpcode::BranchIf, 0, 0, 0, 0),
    };
    const auto definedUsage = analyzeXIRRegisterUsage(predicateDefined);
    assert(definedUsage.readsPredicate);
    assert(definedUsage.writesPredicate);
    assert(!definedUsage.predicateLiveIn);

    return 0;
}
