/*
 * Mosaic — XEC persistent arena tests
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECExecutionArena.h>

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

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
        op(XIROpcode::MoveImmediate, 0, 0, 0, 11),
        op(XIROpcode::MoveImmediate, 1, 0, 0, 31),
        op(XIROpcode::Add, 2, 0, 1),
        op(XIROpcode::Store64, 0, 3, 2),
        op(XIROpcode::Halt),
    };

    XECExecutionArena arena({
        .maxProgramInstructions = 32,
        .maxGuestMemoryBytes = 64,
        .maxContexts = 4,
    });
    std::string diagnostic;
    assert(arena.configure(program, 16, 2, diagnostic));

    const auto before = arena.snapshot();
    assert(before.contextCount == 2);
    assert(before.superinstructionCount == 1);

    const auto result = arena.runCPU(0, 32);
    assert(result.completed());

    const auto after = arena.snapshot();
    assert(after.memoryGeneration != before.memoryGeneration);
    assert(after.stateGeneration != before.stateGeneration);

    std::array<std::byte, 8> bytes{};
    assert(arena.readGuestMemory(0, bytes));
    uint64_t value = 0;
    std::memcpy(&value, bytes.data(), sizeof(value));
    assert(value == 42);

    XECMachineState state{};
    assert(arena.readState(0, state));
    assert(state.registers[2] == 42);

    // Bounds and configured resource ceilings are enforced before mutation.
    assert(!arena.readGuestMemory(12, bytes));
    assert(!arena.configure(program, 65, 1, diagnostic));
    const auto preserved = arena.snapshot();
    assert(preserved.guestMemoryBytes == 16);
    assert(preserved.contextCount == 2);

    return 0;
}
