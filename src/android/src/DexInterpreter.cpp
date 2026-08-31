/*
 * Mosaic — experimental DEX interpreter implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bounds-checked baseline interpreter for self-contained Dalvik/DEX
 *         register operations, constants, branches, invokes and returns.
 * AOSP references:
 * - platform/art/runtime/interpreter/interpreter_switch_impl.*
 * - platform/art/libdexfile/dex/instruction.*
 * - source.android.com/docs/core/runtime/dalvik-bytecode
 * Changelog:
 * - 2026-08-31: decode invoke 35c/3rc, delegate calls and implement move-result semantics.
 * - 2026-08-31: initial baseline interpreter and code_item reader.
 */
#include <mosaic/android/DexInterpreter.h>

#include <array>
#include <cstring>
#include <limits>
#include <optional>

namespace mosaic::android {
namespace {

uint16_t read16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) |
           (static_cast<uint16_t>(p[1]) << 8u);
}

uint32_t read32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8u) |
           (static_cast<uint32_t>(p[2]) << 16u) |
           (static_cast<uint32_t>(p[3]) << 24u);
}

bool rangeWithin(size_t offset, size_t length, size_t total) {
    return offset <= total && length <= total - offset;
}

int32_t signExtend4(uint32_t value) {
    value &= 0x0fu;
    return (value & 0x08u) != 0 ? static_cast<int32_t>(value | 0xfffffff0u)
                                : static_cast<int32_t>(value);
}

uint64_t readWide(const DexFrame& frame, uint32_t reg) {
    return static_cast<uint64_t>(frame.registers[reg]) |
           (static_cast<uint64_t>(frame.registers[reg + 1]) << 32u);
}

void writeWide(DexFrame& frame, uint32_t reg, uint64_t value) {
    frame.registers[reg] = static_cast<uint32_t>(value);
    frame.registers[reg + 1] = static_cast<uint32_t>(value >> 32u);
}

bool validRegister(const DexFrame& frame, uint32_t reg) {
    return reg < frame.registers.size();
}

bool validWideRegister(const DexFrame& frame, uint32_t reg) {
    return reg < frame.registers.size() && reg + 1 < frame.registers.size();
}

bool validCodeRange(const DexCodeItemView& code, uint32_t pc, uint32_t units) {
    return pc <= code.instructions.size() && units <= code.instructions.size() - pc;
}

core::Status invalidInstruction(DexInterpreterOutcome& out,
                                uint32_t pc,
                                uint8_t opcode,
                                const char* message) {
    out.exit = DexInterpreterExit::InvalidInstruction;
    out.dexPc = pc;
    out.opcode = opcode;
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool branchTarget(uint32_t pc, int64_t delta, size_t instructionCount, uint32_t& target) {
    const int64_t destination = static_cast<int64_t>(pc) + delta;
    if (destination < 0 || destination >= static_cast<int64_t>(instructionCount)) return false;
    target = static_cast<uint32_t>(destination);
    return true;
}

int32_t asSigned32(DexRegister value) {
    return static_cast<int32_t>(value);
}

DexInvokeKind invokeKind(uint8_t opcode) {
    switch (opcode) {
        case 0x6f: case 0x75: return DexInvokeKind::Super;
        case 0x70: case 0x76: return DexInvokeKind::Direct;
        case 0x71: case 0x77: return DexInvokeKind::Static;
        case 0x72: case 0x78: return DexInvokeKind::Interface;
        case 0x6e: case 0x74:
        default: return DexInvokeKind::Virtual;
    }
}

core::Status dispatchInvoke(DexInterpreterDelegate* delegate,
                            uint8_t opcode,
                            uint32_t pc,
                            uint32_t methodIndex,
                            std::span<const DexRegister> arguments,
                            DexResult& result,
                            DexInterpreterOutcome& out) {
    if (delegate == nullptr) {
        out.exit = DexInterpreterExit::UnhandledOpcode;
        out.dexPc = pc;
        out.opcode = opcode;
        return core::Status::error(core::StatusCode::Unsupported,
                                   "DEX invoke requires a runtime delegate");
    }

    DexInvokeRequest request;
    request.kind = invokeKind(opcode);
    request.methodIndex = methodIndex;
    request.dexPc = pc;
    request.argumentWords = arguments;
    result = {};
    auto status = delegate->invoke(request, result);
    if (!status) {
        out.exit = DexInterpreterExit::RuntimeError;
        out.dexPc = pc;
        out.opcode = opcode;
    }
    return status;
}

}  // namespace

core::Status parseDexCodeItem(std::span<const uint8_t> dex,
                              uint32_t codeItemOffset,
                              DexCodeItemView& out) {
    out = {};
    constexpr size_t kCodeItemHeaderSize = 16;
    if ((codeItemOffset & 3u) != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "DEX code_item is not four-byte aligned");
    }
    if (!rangeWithin(codeItemOffset, kCodeItemHeaderSize, dex.size())) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "DEX code_item header exceeds file bounds");
    }

    const uint8_t* header = dex.data() + codeItemOffset;
    out.registersSize = read16(header);
    out.insSize = read16(header + 2);
    out.outsSize = read16(header + 4);
    out.triesSize = read16(header + 6);
    out.debugInfoOffset = read32(header + 8);
    const uint32_t instructionUnits = read32(header + 12);

    if (out.insSize > out.registersSize) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "DEX code_item has more incoming words than registers");
    }
    if (out.debugInfoOffset != 0 && out.debugInfoOffset >= dex.size()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "DEX code_item debug_info_off exceeds file bounds");
    }
    if (instructionUnits == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "DEX code_item contains no instructions");
    }

    const uint64_t instructionBytes = static_cast<uint64_t>(instructionUnits) * 2ull;
    if (instructionBytes > std::numeric_limits<size_t>::max() ||
        !rangeWithin(static_cast<size_t>(codeItemOffset) + kCodeItemHeaderSize,
                     static_cast<size_t>(instructionBytes), dex.size())) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "DEX code_item instructions exceed file bounds");
    }

    // The host is little-endian on supported Apple targets, but avoid exposing
    // an unaligned uint16_t span into arbitrary package bytes. code_item is
    // required to be 4-byte aligned and insns begins at +16, so the cast is
    // aligned after the explicit validation above.
    const auto* instructions = reinterpret_cast<const uint16_t*>(
        dex.data() + codeItemOffset + kCodeItemHeaderSize);
    out.instructions = std::span<const uint16_t>(instructions, instructionUnits);
    return core::Status::ok();
}

core::Status interpretDexCode(const DexCodeItemView& code,
                              DexFrame& frame,
                              DexInterpreterDelegate* delegate,
                              uint64_t maxSteps,
                              DexInterpreterOutcome& out) {
    out = {};
    if (code.instructions.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "DEX interpreter received an empty code item");
    }
    if (code.triesSize != 0) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "DEX exception handlers are not implemented yet");
    }
    if (maxSteps == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "DEX interpreter step limit must be non-zero");
    }
    if (frame.registers.empty()) frame.registers.resize(code.registersSize);
    if (frame.registers.size() != code.registersSize) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "DEX frame register count does not match code_item");
    }
    if (frame.dexPc >= code.instructions.size()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "DEX frame PC starts outside method code");
    }

    std::optional<DexResult> pendingInvokeResult;
    uint32_t pendingResultPc = std::numeric_limits<uint32_t>::max();

    for (uint64_t step = 0; step < maxSteps; ++step) {
        const uint32_t pc = frame.dexPc;
        if (pendingInvokeResult.has_value() && pc != pendingResultPc) {
            pendingInvokeResult.reset();
            pendingResultPc = std::numeric_limits<uint32_t>::max();
        }

        const uint16_t first = code.instructions[pc];
        const uint8_t opcode = static_cast<uint8_t>(first & 0xffu);
        out.dexPc = pc;
        out.opcode = opcode;

        switch (opcode) {
            case 0x00: {  // nop (10x). Payload pseudo-instructions are not executable here.
                if ((first >> 8u) != 0) {
                    return invalidInstruction(out, pc, opcode,
                                              "DEX payload pseudo-instruction executed as nop");
                }
                frame.dexPc = pc + 1;
                break;
            }
            case 0x01: {  // move vA, vB (12x)
                const uint32_t dst = (first >> 8u) & 0x0fu;
                const uint32_t src = (first >> 12u) & 0x0fu;
                if (!validRegister(frame, dst) || !validRegister(frame, src)) {
                    return invalidInstruction(out, pc, opcode, "DEX move register exceeds frame");
                }
                frame.registers[dst] = frame.registers[src];
                frame.dexPc = pc + 1;
                break;
            }
            case 0x02: {  // move/from16 vAA, vBBBB (22x)
                if (!validCodeRange(code, pc, 2)) {
                    return invalidInstruction(out, pc, opcode, "truncated DEX move/from16");
                }
                const uint32_t dst = first >> 8u;
                const uint32_t src = code.instructions[pc + 1];
                if (!validRegister(frame, dst) || !validRegister(frame, src)) {
                    return invalidInstruction(out, pc, opcode, "DEX move/from16 register exceeds frame");
                }
                frame.registers[dst] = frame.registers[src];
                frame.dexPc = pc + 2;
                break;
            }
            case 0x03: {  // move/16 vAAAA, vBBBB (32x)
                if (!validCodeRange(code, pc, 3) || (first >> 8u) != 0) {
                    return invalidInstruction(out, pc, opcode, "malformed DEX move/16");
                }
                const uint32_t dst = code.instructions[pc + 1];
                const uint32_t src = code.instructions[pc + 2];
                if (!validRegister(frame, dst) || !validRegister(frame, src)) {
                    return invalidInstruction(out, pc, opcode, "DEX move/16 register exceeds frame");
                }
                frame.registers[dst] = frame.registers[src];
                frame.dexPc = pc + 3;
                break;
            }
            case 0x04: {  // move-wide vA, vB (12x)
                const uint32_t dst = (first >> 8u) & 0x0fu;
                const uint32_t src = (first >> 12u) & 0x0fu;
                if (!validWideRegister(frame, dst) || !validWideRegister(frame, src)) {
                    return invalidInstruction(out, pc, opcode, "DEX move-wide register pair exceeds frame");
                }
                const uint64_t value = readWide(frame, src);
                writeWide(frame, dst, value);
                frame.dexPc = pc + 1;
                break;
            }
            case 0x0a:  // move-result vAA (11x)
            case 0x0b:  // move-result-wide vAA (11x)
            case 0x0c: {  // move-result-object vAA (11x)
                const uint32_t dst = first >> 8u;
                if (!pendingInvokeResult.has_value() || pendingResultPc != pc) {
                    return invalidInstruction(out, pc, opcode,
                                              "DEX move-result does not immediately follow an invoke result");
                }
                const DexResult result = *pendingInvokeResult;
                if (opcode == 0x0a) {
                    if (result.kind != DexValueKind::Int32 || !validRegister(frame, dst)) {
                        return invalidInstruction(out, pc, opcode,
                                                  "DEX move-result type/register is invalid");
                    }
                    frame.registers[dst] = static_cast<uint32_t>(result.bits);
                } else if (opcode == 0x0b) {
                    if (result.kind != DexValueKind::Wide64 || !validWideRegister(frame, dst)) {
                        return invalidInstruction(out, pc, opcode,
                                                  "DEX move-result-wide type/register is invalid");
                    }
                    writeWide(frame, dst, result.bits);
                } else {
                    if (result.kind != DexValueKind::ObjectReference || !validRegister(frame, dst)) {
                        return invalidInstruction(out, pc, opcode,
                                                  "DEX move-result-object type/register is invalid");
                    }
                    frame.registers[dst] = static_cast<uint32_t>(result.bits);
                }
                pendingInvokeResult.reset();
                pendingResultPc = std::numeric_limits<uint32_t>::max();
                frame.dexPc = pc + 1;
                break;
            }
            case 0x0e:  // return-void (10x)
                if ((first >> 8u) != 0) {
                    return invalidInstruction(out, pc, opcode, "malformed DEX return-void");
                }
                out.exit = DexInterpreterExit::Returned;
                out.result = {};
                return core::Status::ok();
            case 0x0f:  // return vAA (11x)
            case 0x11: {  // return-object vAA (11x)
                const uint32_t reg = first >> 8u;
                if (!validRegister(frame, reg)) {
                    return invalidInstruction(out, pc, opcode, "DEX return register exceeds frame");
                }
                out.exit = DexInterpreterExit::Returned;
                out.result.kind = opcode == 0x11 ? DexValueKind::ObjectReference : DexValueKind::Int32;
                out.result.bits = frame.registers[reg];
                return core::Status::ok();
            }
            case 0x10: {  // return-wide vAA (11x)
                const uint32_t reg = first >> 8u;
                if (!validWideRegister(frame, reg)) {
                    return invalidInstruction(out, pc, opcode, "DEX return-wide register pair exceeds frame");
                }
                out.exit = DexInterpreterExit::Returned;
                out.result.kind = DexValueKind::Wide64;
                out.result.bits = readWide(frame, reg);
                return core::Status::ok();
            }
            case 0x12: {  // const/4 vA, #+B (11n)
                const uint32_t dst = (first >> 8u) & 0x0fu;
                const int32_t literal = signExtend4(first >> 12u);
                if (!validRegister(frame, dst)) {
                    return invalidInstruction(out, pc, opcode, "DEX const/4 register exceeds frame");
                }
                frame.registers[dst] = static_cast<uint32_t>(literal);
                frame.dexPc = pc + 1;
                break;
            }
            case 0x13: {  // const/16 vAA, #+BBBB (21s)
                if (!validCodeRange(code, pc, 2)) {
                    return invalidInstruction(out, pc, opcode, "truncated DEX const/16");
                }
                const uint32_t dst = first >> 8u;
                const int32_t literal = static_cast<int16_t>(code.instructions[pc + 1]);
                if (!validRegister(frame, dst)) {
                    return invalidInstruction(out, pc, opcode, "DEX const/16 register exceeds frame");
                }
                frame.registers[dst] = static_cast<uint32_t>(literal);
                frame.dexPc = pc + 2;
                break;
            }
            case 0x14: {  // const vAA, #+BBBBBBBB (31i)
                if (!validCodeRange(code, pc, 3)) {
                    return invalidInstruction(out, pc, opcode, "truncated DEX const");
                }
                const uint32_t dst = first >> 8u;
                const uint32_t literal = static_cast<uint32_t>(code.instructions[pc + 1]) |
                                         (static_cast<uint32_t>(code.instructions[pc + 2]) << 16u);
                if (!validRegister(frame, dst)) {
                    return invalidInstruction(out, pc, opcode, "DEX const register exceeds frame");
                }
                frame.registers[dst] = literal;
                frame.dexPc = pc + 3;
                break;
            }
            case 0x15: {  // const/high16 vAA, #+BBBB0000 (21h)
                if (!validCodeRange(code, pc, 2)) {
                    return invalidInstruction(out, pc, opcode, "truncated DEX const/high16");
                }
                const uint32_t dst = first >> 8u;
                if (!validRegister(frame, dst)) {
                    return invalidInstruction(out, pc, opcode, "DEX const/high16 register exceeds frame");
                }
                frame.registers[dst] = static_cast<uint32_t>(code.instructions[pc + 1]) << 16u;
                frame.dexPc = pc + 2;
                break;
            }
            case 0x16: {  // const-wide/16 vAA, #+BBBB (21s)
                if (!validCodeRange(code, pc, 2)) {
                    return invalidInstruction(out, pc, opcode, "truncated DEX const-wide/16");
                }
                const uint32_t dst = first >> 8u;
                if (!validWideRegister(frame, dst)) {
                    return invalidInstruction(out, pc, opcode, "DEX const-wide/16 pair exceeds frame");
                }
                const int64_t literal = static_cast<int16_t>(code.instructions[pc + 1]);
                writeWide(frame, dst, static_cast<uint64_t>(literal));
                frame.dexPc = pc + 2;
                break;
            }
            case 0x17: {  // const-wide/32 vAA, #+BBBBBBBB (31i)
                if (!validCodeRange(code, pc, 3)) {
                    return invalidInstruction(out, pc, opcode, "truncated DEX const-wide/32");
                }
                const uint32_t dst = first >> 8u;
                if (!validWideRegister(frame, dst)) {
                    return invalidInstruction(out, pc, opcode, "DEX const-wide/32 pair exceeds frame");
                }
                const uint32_t raw = static_cast<uint32_t>(code.instructions[pc + 1]) |
                                     (static_cast<uint32_t>(code.instructions[pc + 2]) << 16u);
                const int64_t literal = static_cast<int32_t>(raw);
                writeWide(frame, dst, static_cast<uint64_t>(literal));
                frame.dexPc = pc + 3;
                break;
            }
            case 0x18: {  // const-wide vAA, #+BBBBBBBBBBBBBBBB (51l)
                if (!validCodeRange(code, pc, 5)) {
                    return invalidInstruction(out, pc, opcode, "truncated DEX const-wide");
                }
                const uint32_t dst = first >> 8u;
                if (!validWideRegister(frame, dst)) {
                    return invalidInstruction(out, pc, opcode, "DEX const-wide pair exceeds frame");
                }
                uint64_t literal = 0;
                for (uint32_t index = 0; index < 4; ++index) {
                    literal |= static_cast<uint64_t>(code.instructions[pc + 1 + index]) << (index * 16u);
                }
                writeWide(frame, dst, literal);
                frame.dexPc = pc + 5;
                break;
            }
            case 0x19: {  // const-wide/high16 vAA, #+BBBB000000000000 (21h)
                if (!validCodeRange(code, pc, 2)) {
                    return invalidInstruction(out, pc, opcode, "truncated DEX const-wide/high16");
                }
                const uint32_t dst = first >> 8u;
                if (!validWideRegister(frame, dst)) {
                    return invalidInstruction(out, pc, opcode, "DEX const-wide/high16 pair exceeds frame");
                }
                const uint64_t literal = static_cast<uint64_t>(code.instructions[pc + 1]) << 48u;
                writeWide(frame, dst, literal);
                frame.dexPc = pc + 2;
                break;
            }
            case 0x28: {  // goto +AA (10t)
                const int32_t delta = static_cast<int8_t>(first >> 8u);
                uint32_t target = 0;
                if (delta == 0 || !branchTarget(pc, delta, code.instructions.size(), target)) {
                    return invalidInstruction(out, pc, opcode, "DEX goto target is invalid");
                }
                frame.dexPc = target;
                break;
            }
            case 0x29: {  // goto/16 +AAAA (20t)
                if (!validCodeRange(code, pc, 2) || (first >> 8u) != 0) {
                    return invalidInstruction(out, pc, opcode, "malformed DEX goto/16");
                }
                const int32_t delta = static_cast<int16_t>(code.instructions[pc + 1]);
                uint32_t target = 0;
                if (delta == 0 || !branchTarget(pc, delta, code.instructions.size(), target)) {
                    return invalidInstruction(out, pc, opcode, "DEX goto/16 target is invalid");
                }
                frame.dexPc = target;
                break;
            }
            case 0x2a: {  // goto/32 +AAAAAAAA (30t)
                if (!validCodeRange(code, pc, 3) || (first >> 8u) != 0) {
                    return invalidInstruction(out, pc, opcode, "malformed DEX goto/32");
                }
                const uint32_t raw = static_cast<uint32_t>(code.instructions[pc + 1]) |
                                     (static_cast<uint32_t>(code.instructions[pc + 2]) << 16u);
                const int32_t delta = static_cast<int32_t>(raw);
                uint32_t target = 0;
                if (!branchTarget(pc, delta, code.instructions.size(), target)) {
                    return invalidInstruction(out, pc, opcode, "DEX goto/32 target is invalid");
                }
                frame.dexPc = target;
                break;
            }
            case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37: {
                // if-eq/ne/lt/ge/gt/le vA, vB, +CCCC (22t)
                if (!validCodeRange(code, pc, 2)) {
                    return invalidInstruction(out, pc, opcode, "truncated DEX if-test");
                }
                const uint32_t lhsReg = (first >> 8u) & 0x0fu;
                const uint32_t rhsReg = (first >> 12u) & 0x0fu;
                if (!validRegister(frame, lhsReg) || !validRegister(frame, rhsReg)) {
                    return invalidInstruction(out, pc, opcode, "DEX if-test register exceeds frame");
                }
                const int32_t lhs = asSigned32(frame.registers[lhsReg]);
                const int32_t rhs = asSigned32(frame.registers[rhsReg]);
                bool take = false;
                switch (opcode) {
                    case 0x32: take = lhs == rhs; break;
                    case 0x33: take = lhs != rhs; break;
                    case 0x34: take = lhs < rhs; break;
                    case 0x35: take = lhs >= rhs; break;
                    case 0x36: take = lhs > rhs; break;
                    case 0x37: take = lhs <= rhs; break;
                    default: break;
                }
                if (!take) {
                    frame.dexPc = pc + 2;
                    break;
                }
                const int32_t delta = static_cast<int16_t>(code.instructions[pc + 1]);
                uint32_t target = 0;
                if (delta == 0 || !branchTarget(pc, delta, code.instructions.size(), target)) {
                    return invalidInstruction(out, pc, opcode, "DEX if-test target is invalid");
                }
                frame.dexPc = target;
                break;
            }
            case 0x38: case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d: {
                // if-eqz/nez/ltz/gez/gtz/lez vAA, +BBBB (21t)
                if (!validCodeRange(code, pc, 2)) {
                    return invalidInstruction(out, pc, opcode, "truncated DEX if-testz");
                }
                const uint32_t reg = first >> 8u;
                if (!validRegister(frame, reg)) {
                    return invalidInstruction(out, pc, opcode, "DEX if-testz register exceeds frame");
                }
                const int32_t value = asSigned32(frame.registers[reg]);
                bool take = false;
                switch (opcode) {
                    case 0x38: take = value == 0; break;
                    case 0x39: take = value != 0; break;
                    case 0x3a: take = value < 0; break;
                    case 0x3b: take = value >= 0; break;
                    case 0x3c: take = value > 0; break;
                    case 0x3d: take = value <= 0; break;
                    default: break;
                }
                if (!take) {
                    frame.dexPc = pc + 2;
                    break;
                }
                const int32_t delta = static_cast<int16_t>(code.instructions[pc + 1]);
                uint32_t target = 0;
                if (delta == 0 || !branchTarget(pc, delta, code.instructions.size(), target)) {
                    return invalidInstruction(out, pc, opcode, "DEX if-testz target is invalid");
                }
                frame.dexPc = target;
                break;
            }
            case 0x6e: case 0x6f: case 0x70: case 0x71: case 0x72: {
                // invoke-kind {vC,vD,vE,vF,vG}, meth@BBBB (35c)
                if (!validCodeRange(code, pc, 3)) {
                    return invalidInstruction(out, pc, opcode, "truncated DEX invoke-kind");
                }
                const uint32_t argumentCount = first >> 12u;
                const uint32_t registerG = (first >> 8u) & 0x0fu;
                if (argumentCount > 5 || argumentCount > code.outsSize) {
                    return invalidInstruction(out, pc, opcode,
                                              "DEX invoke-kind argument count exceeds call frame");
                }
                const uint16_t packed = code.instructions[pc + 2];
                const std::array<uint32_t, 5> registerIndices = {
                    static_cast<uint32_t>(packed & 0x0fu),
                    static_cast<uint32_t>((packed >> 4u) & 0x0fu),
                    static_cast<uint32_t>((packed >> 8u) & 0x0fu),
                    static_cast<uint32_t>((packed >> 12u) & 0x0fu),
                    registerG,
                };
                std::array<DexRegister, 5> arguments{};
                for (uint32_t index = 0; index < argumentCount; ++index) {
                    if (!validRegister(frame, registerIndices[index])) {
                        return invalidInstruction(out, pc, opcode,
                                                  "DEX invoke-kind argument register exceeds frame");
                    }
                    arguments[index] = frame.registers[registerIndices[index]];
                }

                DexResult result;
                auto status = dispatchInvoke(delegate, opcode, pc,
                                             code.instructions[pc + 1],
                                             std::span<const DexRegister>(arguments.data(), argumentCount),
                                             result, out);
                if (!status) return status;
                frame.dexPc = pc + 3;
                if (result.kind != DexValueKind::Void) {
                    pendingInvokeResult = result;
                    pendingResultPc = frame.dexPc;
                }
                break;
            }
            case 0x74: case 0x75: case 0x76: case 0x77: case 0x78: {
                // invoke-kind/range {vCCCC .. vNNNN}, meth@BBBB (3rc)
                if (!validCodeRange(code, pc, 3)) {
                    return invalidInstruction(out, pc, opcode, "truncated DEX invoke-kind/range");
                }
                const uint32_t argumentCount = first >> 8u;
                const uint32_t firstRegister = code.instructions[pc + 2];
                if (argumentCount > code.outsSize) {
                    return invalidInstruction(out, pc, opcode,
                                              "DEX invoke-kind/range argument count exceeds call frame");
                }
                if (argumentCount != 0 &&
                    (firstRegister >= frame.registers.size() ||
                     argumentCount > frame.registers.size() - firstRegister)) {
                    return invalidInstruction(out, pc, opcode,
                                              "DEX invoke-kind/range registers exceed frame");
                }
                std::span<const DexRegister> arguments;
                if (argumentCount != 0) {
                    arguments = std::span<const DexRegister>(
                        frame.registers.data() + firstRegister, argumentCount);
                }

                DexResult result;
                auto status = dispatchInvoke(delegate, opcode, pc,
                                             code.instructions[pc + 1], arguments,
                                             result, out);
                if (!status) return status;
                frame.dexPc = pc + 3;
                if (result.kind != DexValueKind::Void) {
                    pendingInvokeResult = result;
                    pendingResultPc = frame.dexPc;
                }
                break;
            }
            default:
                out.exit = DexInterpreterExit::UnhandledOpcode;
                return core::Status::error(core::StatusCode::Unsupported,
                                           "DEX opcode is not implemented by the baseline interpreter");
        }

        if (frame.dexPc >= code.instructions.size()) {
            return invalidInstruction(out, pc, opcode,
                                      "DEX execution fell off the end of the method");
        }
    }

    out.exit = DexInterpreterExit::StepLimitExceeded;
    out.dexPc = frame.dexPc;
    out.opcode = static_cast<uint8_t>(code.instructions[frame.dexPc] & 0xffu);
    return core::Status::error(core::StatusCode::Unsupported,
                               "DEX interpreter step limit exceeded");
}

core::Status interpretDexCode(const DexCodeItemView& code,
                              DexFrame& frame,
                              uint64_t maxSteps,
                              DexInterpreterOutcome& out) {
    return interpretDexCode(code, frame, nullptr, maxSteps, out);
}

}  // namespace mosaic::android
