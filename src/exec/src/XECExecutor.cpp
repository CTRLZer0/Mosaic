/*
 * Mosaic — XEC CPU execution tier
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: CPU implementation of XIR execution and conservative superinstruction
 * selection. Superinstructions are used only when their interior PCs are not
 * branch targets, preserving arbitrary valid entry points.
 * Changelog:
 * - 2026-08-31: initial scalar and two three-op superinstruction paths.
 */
#include <mosaic/exec/XECExecutor.h>

#include <cstring>
#include <limits>
#include <vector>

namespace mosaic::exec {
namespace {

constexpr uint32_t kRegisterCount = 32;
constexpr uint8_t kSuperinstructionLength = 3;

[[nodiscard]] bool validRegister(uint32_t index) noexcept {
    return index < kRegisterCount;
}

[[nodiscard]] bool addAddress(uint64_t base, uint64_t offset, uint64_t& result) noexcept {
    if (offset > std::numeric_limits<uint64_t>::max() - base) return false;
    result = base + offset;
    return true;
}

[[nodiscard]] bool validMemoryRange(uint64_t address, size_t memorySize) noexcept {
    if (address > memorySize) return false;
    return memorySize - static_cast<size_t>(address) >= sizeof(uint64_t);
}

[[nodiscard]] uint64_t load64(std::span<const std::byte> memory, uint64_t address) noexcept {
    uint64_t value = 0;
    std::memcpy(&value, memory.data() + static_cast<size_t>(address), sizeof(value));
    return value;
}

void store64(std::span<std::byte> memory, uint64_t address, uint64_t value) noexcept {
    std::memcpy(memory.data() + static_cast<size_t>(address), &value, sizeof(value));
}

[[nodiscard]] XECStatus statusFromState(const XECMachineState& state) noexcept {
    if (state.status <= static_cast<uint32_t>(XECStatus::BackendFailure))
        return static_cast<XECStatus>(state.status);
    return XECStatus::BackendFailure;
}

void setStatus(XECMachineState& state, XECStatus status) noexcept {
    state.status = static_cast<uint32_t>(status);
}

void beginInstruction(XECMachineState& state, uint64_t pc) noexcept {
    state.programCounter = pc + 1;
    ++state.steps;
}

[[nodiscard]] bool executeScalar(std::span<const XIRInstruction> program,
                                 std::span<std::byte> memory,
                                 XECMachineState& state) {
    const uint64_t pc = state.programCounter;
    if (pc >= program.size()) {
        setStatus(state, XECStatus::InvalidBranchTarget);
        return false;
    }

    const XIRInstruction& op = program[static_cast<size_t>(pc)];
    beginInstruction(state, pc);

    switch (static_cast<XIROpcode>(op.opcode)) {
        case XIROpcode::Nop:
            return true;

        case XIROpcode::MoveImmediate:
            if (!validRegister(op.destination)) {
                setStatus(state, XECStatus::InvalidRegister);
                return false;
            }
            state.registers[op.destination] = op.immediate;
            return true;

        case XIROpcode::Move:
            if (!validRegister(op.destination) || !validRegister(op.source0)) {
                setStatus(state, XECStatus::InvalidRegister);
                return false;
            }
            state.registers[op.destination] = state.registers[op.source0];
            return true;

        case XIROpcode::Add:
        case XIROpcode::Subtract:
        case XIROpcode::BitAnd:
        case XIROpcode::BitOr:
        case XIROpcode::BitXor:
        case XIROpcode::ShiftLeft:
        case XIROpcode::ShiftRight: {
            if (!validRegister(op.destination) || !validRegister(op.source0) ||
                !validRegister(op.source1)) {
                setStatus(state, XECStatus::InvalidRegister);
                return false;
            }
            const uint64_t lhs = state.registers[op.source0];
            const uint64_t rhs = state.registers[op.source1];
            switch (static_cast<XIROpcode>(op.opcode)) {
                case XIROpcode::Add: state.registers[op.destination] = lhs + rhs; break;
                case XIROpcode::Subtract: state.registers[op.destination] = lhs - rhs; break;
                case XIROpcode::BitAnd: state.registers[op.destination] = lhs & rhs; break;
                case XIROpcode::BitOr: state.registers[op.destination] = lhs | rhs; break;
                case XIROpcode::BitXor: state.registers[op.destination] = lhs ^ rhs; break;
                case XIROpcode::ShiftLeft: state.registers[op.destination] = lhs << (rhs & 63); break;
                case XIROpcode::ShiftRight: state.registers[op.destination] = lhs >> (rhs & 63); break;
                default: break;
            }
            return true;
        }

        case XIROpcode::Load64: {
            if (!validRegister(op.destination) || !validRegister(op.source0)) {
                setStatus(state, XECStatus::InvalidRegister);
                return false;
            }
            uint64_t address = 0;
            if (!addAddress(state.registers[op.source0], op.immediate, address) ||
                !validMemoryRange(address, memory.size())) {
                setStatus(state, XECStatus::InvalidMemoryAccess);
                return false;
            }
            state.registers[op.destination] = load64(memory, address);
            return true;
        }

        case XIROpcode::Store64: {
            if (!validRegister(op.source0) || !validRegister(op.source1)) {
                setStatus(state, XECStatus::InvalidRegister);
                return false;
            }
            uint64_t address = 0;
            if (!addAddress(state.registers[op.source0], op.immediate, address) ||
                !validMemoryRange(address, memory.size())) {
                setStatus(state, XECStatus::InvalidMemoryAccess);
                return false;
            }
            store64(memory, address, state.registers[op.source1]);
            return true;
        }

        case XIROpcode::CompareEqual:
            if (!validRegister(op.source0) || !validRegister(op.source1)) {
                setStatus(state, XECStatus::InvalidRegister);
                return false;
            }
            state.predicate = state.registers[op.source0] == state.registers[op.source1] ? 1U : 0U;
            return true;

        case XIROpcode::BranchIf:
            if (state.predicate != 0) {
                if (op.immediate >= program.size()) {
                    setStatus(state, XECStatus::InvalidBranchTarget);
                    return false;
                }
                state.programCounter = op.immediate;
            }
            return true;

        case XIROpcode::Halt:
            setStatus(state, XECStatus::Halted);
            return false;
    }

    setStatus(state, XECStatus::InvalidOpcode);
    return false;
}

[[nodiscard]] bool executeMovePairAdd(std::span<const XIRInstruction> program,
                                      XECMachineState& state) {
    const uint64_t pc = state.programCounter;
    const auto& first = program[static_cast<size_t>(pc)];
    const auto& second = program[static_cast<size_t>(pc + 1)];
    const auto& add = program[static_cast<size_t>(pc + 2)];

    beginInstruction(state, pc);
    if (!validRegister(first.destination)) {
        setStatus(state, XECStatus::InvalidRegister);
        return false;
    }
    state.registers[first.destination] = first.immediate;

    beginInstruction(state, pc + 1);
    if (!validRegister(second.destination)) {
        setStatus(state, XECStatus::InvalidRegister);
        return false;
    }
    state.registers[second.destination] = second.immediate;

    beginInstruction(state, pc + 2);
    if (!validRegister(add.destination) || !validRegister(add.source0) || !validRegister(add.source1)) {
        setStatus(state, XECStatus::InvalidRegister);
        return false;
    }
    state.registers[add.destination] = state.registers[add.source0] + state.registers[add.source1];
    return true;
}

[[nodiscard]] bool executeLoadAddStore(std::span<const XIRInstruction> program,
                                       std::span<std::byte> memory,
                                       XECMachineState& state) {
    const uint64_t pc = state.programCounter;
    const auto& load = program[static_cast<size_t>(pc)];
    const auto& add = program[static_cast<size_t>(pc + 1)];
    const auto& store = program[static_cast<size_t>(pc + 2)];

    beginInstruction(state, pc);
    if (!validRegister(load.destination) || !validRegister(load.source0)) {
        setStatus(state, XECStatus::InvalidRegister);
        return false;
    }
    uint64_t loadAddress = 0;
    if (!addAddress(state.registers[load.source0], load.immediate, loadAddress) ||
        !validMemoryRange(loadAddress, memory.size())) {
        setStatus(state, XECStatus::InvalidMemoryAccess);
        return false;
    }
    state.registers[load.destination] = load64(memory, loadAddress);

    beginInstruction(state, pc + 1);
    if (!validRegister(add.destination) || !validRegister(add.source0) || !validRegister(add.source1)) {
        setStatus(state, XECStatus::InvalidRegister);
        return false;
    }
    state.registers[add.destination] = state.registers[add.source0] + state.registers[add.source1];

    beginInstruction(state, pc + 2);
    if (!validRegister(store.source0) || !validRegister(store.source1)) {
        setStatus(state, XECStatus::InvalidRegister);
        return false;
    }
    uint64_t storeAddress = 0;
    if (!addAddress(state.registers[store.source0], store.immediate, storeAddress) ||
        !validMemoryRange(storeAddress, memory.size())) {
        setStatus(state, XECStatus::InvalidMemoryAccess);
        return false;
    }
    store64(memory, storeAddress, state.registers[store.source1]);
    return true;
}

[[nodiscard]] bool isOpcode(const XIRInstruction& instruction, XIROpcode opcode) noexcept {
    return instruction.opcode == static_cast<uint32_t>(opcode);
}

}  // namespace

bool XECCompiler::compile(std::span<const XIRInstruction> source,
                          XECCompiledProgram& output,
                          std::string& diagnostic) {
    output = {};
    diagnostic.clear();
    if (source.empty()) {
        diagnostic = "XIR program is empty";
        return false;
    }
    if (source.size() > std::numeric_limits<uint32_t>::max()) {
        diagnostic = "XIR program exceeds 32-bit program-counter indexing";
        return false;
    }

    output.instructions.assign(source.begin(), source.end());
    output.dispatchByPC.assign(source.size(), XECDispatchKind::Scalar);

    std::vector<bool> branchTarget(source.size(), false);
    for (const auto& instruction : source) {
        if (!isOpcode(instruction, XIROpcode::BranchIf)) continue;
        if (instruction.immediate < source.size())
            branchTarget[static_cast<size_t>(instruction.immediate)] = true;
    }

    for (size_t pc = 0; pc + 2 < source.size(); ++pc) {
        if (branchTarget[pc + 1] || branchTarget[pc + 2]) continue;

        const auto& a = source[pc];
        const auto& b = source[pc + 1];
        const auto& c = source[pc + 2];

        if (isOpcode(a, XIROpcode::MoveImmediate) &&
            isOpcode(b, XIROpcode::MoveImmediate) &&
            isOpcode(c, XIROpcode::Add) &&
            c.source0 == a.destination && c.source1 == b.destination) {
            output.dispatchByPC[pc] = XECDispatchKind::MovePairAdd;
            ++output.superinstructionCount;
            pc += 2;
            continue;
        }

        if (isOpcode(a, XIROpcode::Load64) &&
            isOpcode(b, XIROpcode::Add) &&
            isOpcode(c, XIROpcode::Store64) &&
            b.source0 == a.destination && c.source1 == b.destination) {
            output.dispatchByPC[pc] = XECDispatchKind::LoadAddStore;
            ++output.superinstructionCount;
            pc += 2;
        }
    }

    return true;
}

XECExecutionResult XECCPUExecutor::execute(const XECCompiledProgram& program,
                                           std::span<std::byte> memory,
                                           XECMachineState& state,
                                           uint64_t instructionBudget) const {
    if (program.empty() || program.dispatchByPC.size() != program.instructions.size()) {
        return {
            .status = XECStatus::BackendFailure,
            .steps = state.steps,
            .diagnostic = "invalid compiled XIR program",
        };
    }

    if (statusFromState(state) != XECStatus::Running) {
        return {
            .status = statusFromState(state),
            .steps = state.steps,
            .diagnostic = "machine state is not runnable",
        };
    }

    uint64_t consumed = 0;
    const std::span<const XIRInstruction> instructions(program.instructions);
    while (consumed < instructionBudget && statusFromState(state) == XECStatus::Running) {
        if (state.programCounter >= instructions.size()) {
            setStatus(state, XECStatus::InvalidBranchTarget);
            break;
        }

        const size_t pc = static_cast<size_t>(state.programCounter);
        const XECDispatchKind dispatch = program.dispatchByPC[pc];
        const uint64_t remaining = instructionBudget - consumed;
        const uint64_t beforeSteps = state.steps;

        if (remaining >= kSuperinstructionLength && pc + 2 < instructions.size()) {
            if (dispatch == XECDispatchKind::MovePairAdd) {
                (void)executeMovePairAdd(instructions, state);
            } else if (dispatch == XECDispatchKind::LoadAddStore) {
                (void)executeLoadAddStore(instructions, memory, state);
            } else {
                (void)executeScalar(instructions, memory, state);
            }
        } else {
            (void)executeScalar(instructions, memory, state);
        }

        consumed += state.steps - beforeSteps;
    }

    if (statusFromState(state) == XECStatus::Running)
        setStatus(state, XECStatus::BudgetExhausted);

    return {
        .status = statusFromState(state),
        .steps = state.steps,
        .diagnostic = {},
    };
}

}  // namespace mosaic::exec
