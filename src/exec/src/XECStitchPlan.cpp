/*
 * Mosaic — XEC stitch planning
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECStitchPlan.h>

#include <limits>

#include <mosaic/exec/XIRAnalysis.h>

namespace mosaic::exec {
namespace {

constexpr uint64_t kFNVOffsetBasis = 1469598103934665603ULL;
constexpr uint64_t kFNVPrime = 1099511628211ULL;

void hashWord(uint64_t& hash, uint64_t value) noexcept {
    for (unsigned shift = 0; shift < 64; shift += 8) {
        hash ^= static_cast<uint8_t>((value >> shift) & 0xffU);
        hash *= kFNVPrime;
    }
}

[[nodiscard]] uint64_t nonzeroHash(uint64_t hash) noexcept {
    return hash == 0 ? 1 : hash;
}

[[nodiscard]] bool primitiveForOpcode(XIROpcode opcode,
                                      XECStitchPrimitive& primitive) noexcept {
    switch (opcode) {
        case XIROpcode::Nop: primitive = XECStitchPrimitive::Nop; return true;
        case XIROpcode::MoveImmediate:
            primitive = XECStitchPrimitive::MoveImmediate; return true;
        case XIROpcode::Move: primitive = XECStitchPrimitive::Move; return true;
        case XIROpcode::Add: primitive = XECStitchPrimitive::Add; return true;
        case XIROpcode::Subtract: primitive = XECStitchPrimitive::Subtract; return true;
        case XIROpcode::BitAnd: primitive = XECStitchPrimitive::BitAnd; return true;
        case XIROpcode::BitOr: primitive = XECStitchPrimitive::BitOr; return true;
        case XIROpcode::BitXor: primitive = XECStitchPrimitive::BitXor; return true;
        case XIROpcode::ShiftLeft: primitive = XECStitchPrimitive::ShiftLeft; return true;
        case XIROpcode::ShiftRight: primitive = XECStitchPrimitive::ShiftRight; return true;
        case XIROpcode::Load64: primitive = XECStitchPrimitive::Load64; return true;
        case XIROpcode::Store64: primitive = XECStitchPrimitive::Store64; return true;
        case XIROpcode::CompareEqual:
            primitive = XECStitchPrimitive::CompareEqual; return true;
        case XIROpcode::BranchIf:
        case XIROpcode::Halt:
            return false;
    }
    return false;
}

}  // namespace

std::string_view xecStitchPrimitiveName(XECStitchPrimitive primitive) noexcept {
    switch (primitive) {
        case XECStitchPrimitive::Nop: return "mosaic_xec_stitch_nop";
        case XECStitchPrimitive::MoveImmediate: return "mosaic_xec_stitch_movi";
        case XECStitchPrimitive::Move: return "mosaic_xec_stitch_move";
        case XECStitchPrimitive::Add: return "mosaic_xec_stitch_add";
        case XECStitchPrimitive::Subtract: return "mosaic_xec_stitch_sub";
        case XECStitchPrimitive::BitAnd: return "mosaic_xec_stitch_and";
        case XECStitchPrimitive::BitOr: return "mosaic_xec_stitch_or";
        case XECStitchPrimitive::BitXor: return "mosaic_xec_stitch_xor";
        case XECStitchPrimitive::ShiftLeft: return "mosaic_xec_stitch_shl";
        case XECStitchPrimitive::ShiftRight: return "mosaic_xec_stitch_shr";
        case XECStitchPrimitive::Load64: return "mosaic_xec_stitch_load64";
        case XECStitchPrimitive::Store64: return "mosaic_xec_stitch_store64";
        case XECStitchPrimitive::CompareEqual: return "mosaic_xec_stitch_cmpeq";
    }
    return {};
}

XECStitchPlanResult buildXECStitchPlan(std::span<const XIRInstruction> program,
                                       size_t maximumInstructions) {
    XECStitchPlanResult result;
    const auto validation = validateXIR(program);
    if (!validation.valid()) {
        result.error = XECStitchPlanError::InvalidXIR;
        result.diagnostic = "XEC stitch planner rejected structurally invalid XIR";
        return result;
    }
    if (maximumInstructions == 0 || program.size() > maximumInstructions ||
        program.size() > std::numeric_limits<uint32_t>::max()) {
        result.error = XECStitchPlanError::TooLarge;
        result.diagnostic = "XEC stitch plan exceeds bounded instruction capacity";
        return result;
    }

    result.plan.steps.reserve(program.size());
    uint64_t shapeHash = kFNVOffsetBasis;
    uint64_t contentHash = kFNVOffsetBasis;
    hashWord(shapeHash, program.size());
    hashWord(contentHash, program.size());

    for (size_t index = 0; index < program.size(); ++index) {
        const auto& instruction = program[index];
        const auto opcode = static_cast<XIROpcode>(instruction.opcode);
        XECStitchPrimitive primitive{};
        if (!primitiveForOpcode(opcode, primitive)) {
            result.plan = {};
            result.error = XECStitchPlanError::UnsupportedControlFlow;
            result.diagnostic =
                "XEC stitch tier currently requires straight-line nonterminal XIR";
            return result;
        }

        result.plan.steps.push_back({
            .primitive = primitive,
            .instructionIndex = static_cast<uint32_t>(index),
        });

        // Shape intentionally excludes operands. This is the key allowing one
        // stitched function graph/pipeline to execute many validated blocks
        // that share opcode topology but have different registers/immediates.
        hashWord(shapeHash, static_cast<uint64_t>(primitive));

        hashWord(contentHash, instruction.opcode);
        hashWord(contentHash, instruction.destination);
        hashWord(contentHash, instruction.source0);
        hashWord(contentHash, instruction.source1);
        hashWord(contentHash, instruction.immediate);
    }

    const auto profile = analyzeXIR(program);
    result.plan.shapeHash = nonzeroHash(shapeHash);
    result.plan.contentHash = nonzeroHash(contentHash);
    result.plan.descriptorBytes = program.size_bytes();
    result.plan.readsMemory = profile.readsMemory();
    result.plan.writesMemory = profile.writesMemory();
    result.plan.writesPredicate = profile.predicateOps != 0;
    return result;
}

}  // namespace mosaic::exec
