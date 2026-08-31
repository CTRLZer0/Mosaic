/*
 * Mosaic — XIR analysis
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XIRAnalysis.h>

#include <algorithm>
#include <vector>

namespace mosaic::exec {

XIREffect effectsForInstruction(const XIRInstruction& instruction) noexcept {
    switch (static_cast<XIROpcode>(instruction.opcode)) {
        case XIROpcode::Nop:
            return XIREffect::None;
        case XIROpcode::MoveImmediate:
            return XIREffect::WritesRegisters | XIREffect::MayTrap;
        case XIROpcode::Move:
            return XIREffect::ReadsRegisters | XIREffect::WritesRegisters | XIREffect::MayTrap;
        case XIROpcode::Add:
        case XIROpcode::Subtract:
        case XIROpcode::BitAnd:
        case XIROpcode::BitOr:
        case XIROpcode::BitXor:
        case XIROpcode::ShiftLeft:
        case XIROpcode::ShiftRight:
            return XIREffect::ReadsRegisters | XIREffect::WritesRegisters | XIREffect::MayTrap;
        case XIROpcode::Load64:
            return XIREffect::ReadsRegisters | XIREffect::WritesRegisters |
                   XIREffect::ReadsMemory | XIREffect::MayTrap;
        case XIROpcode::Store64:
            return XIREffect::ReadsRegisters | XIREffect::WritesMemory | XIREffect::MayTrap;
        case XIROpcode::CompareEqual:
            return XIREffect::ReadsRegisters | XIREffect::Predicate | XIREffect::MayTrap;
        case XIROpcode::BranchIf:
            return XIREffect::Predicate | XIREffect::ControlFlow | XIREffect::MayTrap;
        case XIROpcode::Halt:
            return XIREffect::Terminal | XIREffect::ControlFlow;
    }
    return XIREffect::MayTrap;
}

XIRProgramProfile analyzeXIR(std::span<const XIRInstruction> program) {
    XIRProgramProfile profile;
    profile.instructionCount = program.size();
    if (program.empty()) return profile;

    std::vector<bool> branchTargets(program.size(), false);
    size_t straightLineRun = 0;

    for (const auto& instruction : program) {
        const XIREffect effects = effectsForInstruction(instruction);
        profile.aggregateEffects = profile.aggregateEffects | effects;

        switch (static_cast<XIROpcode>(instruction.opcode)) {
            case XIROpcode::Add:
            case XIROpcode::Subtract:
            case XIROpcode::BitAnd:
            case XIROpcode::BitOr:
            case XIROpcode::BitXor:
            case XIROpcode::ShiftLeft:
            case XIROpcode::ShiftRight:
                ++profile.arithmeticOps;
                break;
            case XIROpcode::Load64:
                ++profile.memoryReadOps;
                break;
            case XIROpcode::Store64:
                ++profile.memoryWriteOps;
                break;
            case XIROpcode::CompareEqual:
                ++profile.predicateOps;
                break;
            case XIROpcode::BranchIf:
                ++profile.branchOps;
                if (instruction.immediate < program.size())
                    branchTargets[static_cast<size_t>(instruction.immediate)] = true;
                break;
            case XIROpcode::Halt:
                ++profile.terminalOps;
                break;
            case XIROpcode::Nop:
            case XIROpcode::MoveImmediate:
            case XIROpcode::Move:
                break;
            default:
                ++profile.invalidOpcodes;
                break;
        }

        ++straightLineRun;
        if (hasEffect(effects, XIREffect::ControlFlow)) {
            profile.maximumStraightLineRun = std::max(profile.maximumStraightLineRun, straightLineRun);
            straightLineRun = 0;
        }
    }

    profile.maximumStraightLineRun = std::max(profile.maximumStraightLineRun, straightLineRun);
    profile.branchTargetCount = static_cast<size_t>(
        std::count(branchTargets.begin(), branchTargets.end(), true));
    return profile;
}

}  // namespace mosaic::exec
