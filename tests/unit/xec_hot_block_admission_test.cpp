/*
 * Mosaic — XEC hot-block admission contracts
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECHotBlockAdmission.h>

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
    XECHotBlockAdmissionTable table({
        .maxEntries = 3,
        .maxResidentInstructions = 8,
    });

    const std::array blockA = {
        op(XIROpcode::MoveImmediate, 0, 0, 0, 1),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 2),
        op(XIROpcode::Add, 2, 0, 1),
    };
    auto a = table.acquire(0x1234, XECHotBlockModel::MetalHot, blockA);
    assert(a.status == XECHotBlockAdmissionStatus::Inserted);
    assert(a.handle != 0);

    // Identical block/model reuses the same identity.
    auto a2 = table.acquire(0x1234, XECHotBlockModel::MetalHot, blockA);
    assert(a2.status == XECHotBlockAdmissionStatus::Reused);
    assert(a2.handle == a.handle);

    // Same program in a different execution model is a distinct artifact.
    auto flow = table.acquire(0x1234, XECHotBlockModel::MetalDataflow, blockA);
    assert(flow.status == XECHotBlockAdmissionStatus::Inserted);
    assert(flow.handle != a.handle);

    // Forced 64-bit hash collision must never reuse the wrong program.
    const std::array blockB = {
        op(XIROpcode::MoveImmediate, 7, 0, 0, 99),
        op(XIROpcode::BitXor, 8, 7, 7),
    };
    auto collision = table.acquire(0x1234, XECHotBlockModel::MetalHot, blockB);
    assert(collision.status == XECHotBlockAdmissionStatus::Inserted);
    assert(collision.handle != a.handle);

    auto stats = table.stats();
    assert(stats.residentEntries == 3);
    assert(stats.residentInstructions == 8);
    assert(stats.reuses == 1);
    assert(stats.hashCollisions >= 1);

    // Capacity and instruction budgets fail closed.
    const std::array blockC = {op(XIROpcode::Nop)};
    auto full = table.acquire(0x9999, XECHotBlockModel::MetalHot, blockC);
    assert(full.status == XECHotBlockAdmissionStatus::EntryCapacityExceeded);

    assert(table.erase(flow.handle));
    auto budget = table.acquire(0x9999, XECHotBlockModel::MetalHot,
        std::array{
            op(XIROpcode::Nop), op(XIROpcode::Nop), op(XIROpcode::Nop),
            op(XIROpcode::Nop), op(XIROpcode::Nop), op(XIROpcode::Nop),
        });
    assert(budget.status == XECHotBlockAdmissionStatus::InstructionBudgetExceeded);

    table.clear();
    stats = table.stats();
    assert(stats.residentEntries == 0);
    assert(stats.residentInstructions == 0);
    return 0;
}
