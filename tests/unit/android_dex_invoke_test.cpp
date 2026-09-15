/*
 * Mosaic — delegated DEX invoke contract tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validates 35c/3rc argument decoding, invoke dispatch categories,
 *         move-result typing and runtime delegate failure propagation.
 * Changelog:
 * - 2026-08-31: initial invoke delegate coverage.
 */
#include <cstdint>
#include <span>
#include <vector>

#include <mosaic/android/DexInterpreter.h>

#include "TestSupport.h"

namespace {

class RecordingDelegate final : public mosaic::android::DexInterpreterDelegate {
public:
    mosaic::core::Status invoke(const mosaic::android::DexInvokeRequest& request,
                                mosaic::android::DexResult& result) override {
        kind = request.kind;
        methodIndex = request.methodIndex;
        dexPc = request.dexPc;
        arguments.assign(request.argumentWords.begin(), request.argumentWords.end());
        if (!nextStatus) return nextStatus;
        result = nextResult;
        return mosaic::core::Status::ok();
    }

    bool takePendingException(mosaic::android::DexRegister& result) override {
        if (pendingException == 0) {
            result = 0;
            return false;
        }
        result = pendingException;
        pendingException = 0;
        return true;
    }

    mosaic::android::DexInvokeKind kind = mosaic::android::DexInvokeKind::Virtual;
    uint32_t methodIndex = 0;
    uint32_t dexPc = 0;
    std::vector<mosaic::android::DexRegister> arguments;
    mosaic::core::Status readStaticField(const mosaic::android::DexFieldRequest& request,
                                         mosaic::android::DexResult& result) override {
        fieldIndex = request.fieldIndex;
        dexPc = request.dexPc;
        fieldWasStatic = true;
        fieldWasWrite = false;
        result = nextFieldResult;
        return nextFieldStatus;
    }

    mosaic::core::Status writeStaticField(const mosaic::android::DexFieldRequest& request,
                                          const mosaic::android::DexResult& value) override {
        fieldIndex = request.fieldIndex;
        dexPc = request.dexPc;
        fieldWasStatic = true;
        fieldWasWrite = true;
        fieldValue = value;
        return nextFieldStatus;
    }

    mosaic::core::Status readInstanceField(const mosaic::android::DexFieldRequest& request,
                                           mosaic::android::DexRegister object,
                                           mosaic::android::DexResult& result) override {
        fieldIndex = request.fieldIndex;
        dexPc = request.dexPc;
        fieldObject = object;
        fieldWasStatic = false;
        fieldWasWrite = false;
        result = nextFieldResult;
        return nextFieldStatus;
    }

    mosaic::core::Status writeInstanceField(const mosaic::android::DexFieldRequest& request,
                                            mosaic::android::DexRegister object,
                                            const mosaic::android::DexResult& value) override {
        fieldIndex = request.fieldIndex;
        dexPc = request.dexPc;
        fieldObject = object;
        fieldWasStatic = false;
        fieldWasWrite = true;
        fieldValue = value;
        return nextFieldStatus;
    }

    mosaic::core::Status newArray(const mosaic::android::DexTypeRequest& request,
                                         uint32_t length,
                                         mosaic::android::DexRegister& result) override {
        arrayTypeIndex = request.typeIndex;
        arrayDexPc = request.dexPc;
        arrayElements.assign(length, {arrayElementValueKind, 0});
        result = nextArrayHandle;
        return nextArrayStatus;
    }

    mosaic::core::Status arrayLength(mosaic::android::DexRegister array,
                                      uint32_t& length) override {
        if (array != nextArrayHandle)
            return mosaic::core::Status::error(mosaic::core::StatusCode::InvalidArgument,
                                               "unexpected test array handle");
        length = static_cast<uint32_t>(arrayElements.size());
        return mosaic::core::Status::ok();
    }

    mosaic::core::Status arrayElementKind(mosaic::android::DexRegister array,
                                           mosaic::android::DexValueKind& kind) override {
        if (array != nextArrayHandle)
            return mosaic::core::Status::error(mosaic::core::StatusCode::InvalidArgument,
                                               "unexpected test array handle");
        kind = arrayElementValueKind;
        return mosaic::core::Status::ok();
    }

    mosaic::core::Status writeArrayElement(mosaic::android::DexRegister array, uint32_t index,
                                            const mosaic::android::DexResult& value) override {
        if (array != nextArrayHandle || index >= arrayElements.size())
            return mosaic::core::Status::error(mosaic::core::StatusCode::InvalidArgument,
                                               "unexpected test array write");
        arrayElements[index] = value;
        return mosaic::core::Status::ok();
    }

    mosaic::android::DexResult nextResult;
    mosaic::core::Status nextStatus = mosaic::core::Status::ok();
    mosaic::android::DexResult nextFieldResult;
    mosaic::core::Status nextFieldStatus = mosaic::core::Status::ok();
    uint32_t fieldIndex = 0;
    mosaic::android::DexRegister fieldObject = 0;
    mosaic::android::DexResult fieldValue;
    bool fieldWasStatic = false;
    bool fieldWasWrite = false;
    mosaic::android::DexRegister nextArrayHandle = 0x9000u;
    mosaic::android::DexValueKind arrayElementValueKind =
        mosaic::android::DexValueKind::ObjectReference;
    mosaic::core::Status nextArrayStatus = mosaic::core::Status::ok();
    uint32_t arrayTypeIndex = 0;
    uint32_t arrayDexPc = 0;
    std::vector<mosaic::android::DexResult> arrayElements;
    mosaic::android::DexRegister pendingException = 0;
};

mosaic::android::DexCodeItemView codeView(std::span<const uint16_t> instructions,
                                          uint16_t registers,
                                          uint16_t outs) {
    mosaic::android::DexCodeItemView code;
    code.registersSize = registers;
    code.outsSize = outs;
    code.instructions = instructions;
    return code;
}

}  // namespace

int main() {
    using namespace mosaic;
    using namespace mosaic::android;

    {
        // invoke-super {v1, v3}, method@42 ; return-void
        const uint16_t words[] = {0x206f, 42, 0x0031, 0x000e};
        auto code = codeView(words, 4, 2);
        DexFrame frame;
        frame.registers = {10, 11, 12, 13};
        RecordingDelegate delegate;
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, &delegate, 8, outcome);
        require(static_cast<bool>(status) && outcome.exit == DexInterpreterExit::Returned,
                "35c invoke-super executes through delegate and returns");
        require(delegate.kind == DexInvokeKind::Super && delegate.methodIndex == 42 &&
                    delegate.dexPc == 0 && delegate.arguments.size() == 2 &&
                    delegate.arguments[0] == 11 && delegate.arguments[1] == 13,
                "35c decodes C,D register words in call order");
    }

    {
        // invoke-static {v2}, method@5 ; move-result v0 ; return v0
        const uint16_t words[] = {0x1071, 5, 0x0002, 0x000a, 0x000f};
        auto code = codeView(words, 3, 1);
        DexFrame frame;
        frame.registers = {0, 22, 33};
        RecordingDelegate delegate;
        delegate.nextResult.kind = DexValueKind::Int32;
        delegate.nextResult.bits = 0x12345678u;
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, &delegate, 8, outcome);
        require(static_cast<bool>(status) && delegate.kind == DexInvokeKind::Static &&
                    delegate.arguments.size() == 1 && delegate.arguments[0] == 33,
                "invoke-static delegates one compact argument");
        require(outcome.exit == DexInterpreterExit::Returned &&
                    outcome.result.kind == DexValueKind::Int32 &&
                    outcome.result.bits == 0x12345678u,
                "move-result consumes the immediately preceding Int32 invoke result");
    }

    {
        // invoke-interface/range {v1..v3}, method@9 ; move-result-object v0 ; return-object v0
        const uint16_t words[] = {0x0378, 9, 1, 0x000c, 0x0011};
        auto code = codeView(words, 4, 3);
        DexFrame frame;
        frame.registers = {0, 101, 202, 303};
        RecordingDelegate delegate;
        delegate.nextResult.kind = DexValueKind::ObjectReference;
        delegate.nextResult.bits = 0x00abcdefu;
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, &delegate, 8, outcome);
        require(static_cast<bool>(status) && delegate.kind == DexInvokeKind::Interface &&
                    delegate.arguments == std::vector<DexRegister>({101, 202, 303}),
                "3rc invoke passes a contiguous register span without reordering");
        require(outcome.result.kind == DexValueKind::ObjectReference &&
                    outcome.result.bits == 0x00abcdefu,
                "move-result-object preserves delegated object reference bits");
    }

    {
        // Zero-argument invoke-static/range returning a wide value.
        const uint16_t words[] = {0x0077, 12, 0, 0x010b, 0x0110};
        auto code = codeView(words, 3, 0);
        DexFrame frame;
        frame.registers = {0, 0, 0};
        RecordingDelegate delegate;
        delegate.nextResult.kind = DexValueKind::Wide64;
        delegate.nextResult.bits = 0x1122334455667788ull;
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, &delegate, 8, outcome);
        require(static_cast<bool>(status) && delegate.kind == DexInvokeKind::Static &&
                    delegate.arguments.empty(),
                "zero-argument range invoke exposes an empty argument span safely");
        require(outcome.result.kind == DexValueKind::Wide64 &&
                    outcome.result.bits == 0x1122334455667788ull,
                "move-result-wide reconstructs both result registers");
    }

    {
        const uint16_t words[] = {0x106e, 1, 0x0000, 0x000e};
        auto code = codeView(words, 1, 1);
        DexFrame frame;
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, 8, outcome);
        require(!static_cast<bool>(status) && status.code == core::StatusCode::Unsupported &&
                    outcome.exit == DexInterpreterExit::UnhandledOpcode,
                "invoke remains fail-closed when no semantic delegate is installed");
    }

    {
        // Declares two outgoing words while code_item only reserves one.
        const uint16_t words[] = {0x206e, 1, 0x0010, 0x000e};
        auto code = codeView(words, 2, 1);
        DexFrame frame;
        frame.registers = {1, 2};
        RecordingDelegate delegate;
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, &delegate, 8, outcome);
        require(!static_cast<bool>(status) && status.code == core::StatusCode::InvalidFormat &&
                    outcome.exit == DexInterpreterExit::InvalidInstruction,
                "invoke word count cannot exceed code_item outs_size");
    }

    {
        const uint16_t words[] = {0x000a, 0x000e};
        auto code = codeView(words, 1, 0);
        DexFrame frame;
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, 4, outcome);
        require(!static_cast<bool>(status) && outcome.exit == DexInterpreterExit::InvalidInstruction,
                "move-result without an immediately preceding invoke is rejected");
    }

    {
        const uint16_t words[] = {0x1071, 3, 0x0000, 0x000e};
        auto code = codeView(words, 1, 1);
        DexFrame frame;
        frame.registers = {7};
        RecordingDelegate delegate;
        delegate.nextStatus = core::Status::error(core::StatusCode::NotFound,
                                                   "semantic target missing");
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, &delegate, 4, outcome);
        require(!static_cast<bool>(status) && status.code == core::StatusCode::NotFound &&
                    outcome.exit == DexInterpreterExit::RuntimeError && outcome.dexPc == 0,
                "delegate errors propagate without being rewritten as bytecode errors");
    }

    {
        // Delegate returns an object but bytecode asks for move-result-wide.
        const uint16_t words[] = {0x0071, 4, 0, 0x000b, 0x000e};
        auto code = codeView(words, 2, 0);
        DexFrame frame;
        frame.registers = {0, 0};
        RecordingDelegate delegate;
        delegate.nextResult.kind = DexValueKind::ObjectReference;
        delegate.nextResult.bits = 9;
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, &delegate, 6, outcome);
        require(!static_cast<bool>(status) && outcome.exit == DexInterpreterExit::InvalidInstruction,
                "move-result opcode must match the delegated result category");
    }

    {
        // sget v7, field@9 ; return v7. Mirrors the first real R.layout access
        // in HelloWorldSelfAware and verifies 21c register/index decoding.
        const uint16_t words[] = {0x0760, 9, 0x070f};
        auto code = codeView(words, 8, 0);
        DexFrame frame;
        frame.registers.resize(8, 0);
        RecordingDelegate delegate;
        delegate.nextFieldResult = {DexValueKind::Int32, 0x7f030000u};
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, &delegate, 8, outcome);
        require(static_cast<bool>(status) && delegate.fieldWasStatic &&
                    !delegate.fieldWasWrite && delegate.fieldIndex == 9 &&
                    delegate.dexPc == 0 && frame.registers[7] == 0x7f030000u,
                "sget delegates field identity and writes the returned Int32 register");
        require(outcome.result.kind == DexValueKind::Int32 &&
                    outcome.result.bits == 0x7f030000u,
                "sget result survives a normal return instruction");
    }

    {
        // iput-object v1, v2, field@3 ; iget-object v0, v2, field@3 ; return-object v0.
        const uint16_t words[] = {0x215b, 3, 0x2054, 3, 0x0011};
        auto code = codeView(words, 3, 0);
        DexFrame frame;
        frame.registers = {0, 0x1234u, 0x4321u};
        RecordingDelegate delegate;
        delegate.nextFieldResult = {DexValueKind::ObjectReference, 0x5678u};
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, &delegate, 12, outcome);
        require(static_cast<bool>(status) && !delegate.fieldWasStatic &&
                    !delegate.fieldWasWrite && delegate.fieldIndex == 3 &&
                    delegate.fieldObject == 0x4321u,
                "instance field access preserves object receiver and field index");
        require(outcome.result.kind == DexValueKind::ObjectReference &&
                    outcome.result.bits == 0x5678u,
                "iget-object returns the delegated object reference");
    }

    {
        // iget-wide v0, v2, field@4 ; return-wide v0.
        const uint16_t words[] = {0x2053, 4, 0x0010};
        auto code = codeView(words, 3, 0);
        DexFrame frame;
        frame.registers = {0, 0, 0xbeefu};
        RecordingDelegate delegate;
        delegate.nextFieldResult = {DexValueKind::Wide64, 0x1122334455667788ull};
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, &delegate, 8, outcome);
        require(static_cast<bool>(status) && outcome.result.kind == DexValueKind::Wide64 &&
                    outcome.result.bits == 0x1122334455667788ull,
                "iget-wide preserves both register words and 64-bit result bits");
    }

    {
        // sput-boolean v3, field@12 ; return-void. Narrow primitive variants
        // use the Int32 semantic category while preserving their distinct opcode.
        const uint16_t words[] = {0x036a, 12, 0x000e};
        auto code = codeView(words, 4, 0);
        DexFrame frame;
        frame.registers = {0, 0, 0, 1};
        RecordingDelegate delegate;
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, &delegate, 8, outcome);
        require(static_cast<bool>(status) && delegate.fieldWasStatic &&
                    delegate.fieldWasWrite && delegate.fieldIndex == 12 &&
                    delegate.fieldValue.kind == DexValueKind::Int32 &&
                    delegate.fieldValue.bits == 1,
                "sput-boolean delegates an Int32 field write without app-specific handling");
    }

    {
        // packed-switch v0 over key 5 selects the second return path.
        const uint16_t words[] = {
            0x5012, 0x002b, 0x0007, 0x0000, 0x1112, 0x010f, 0x2112, 0x010f,
            0x0100, 0x0001, 0x0005, 0x0000, 0x0005, 0x0000,
        };
        auto code = codeView(words, 2, 0);
        DexFrame frame;
        frame.registers = {0, 0};
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, 16, outcome);
        require(static_cast<bool>(status) && outcome.exit == DexInterpreterExit::Returned &&
                    outcome.result.kind == DexValueKind::Int32 && outcome.result.bits == 2u,
                "packed-switch resolves signed key and branch offsets from the switch opcode");
    }

    {
        // sparse-switch v0 over key 3 selects the second return path.
        const uint16_t words[] = {
            0x3012, 0x002c, 0x0007, 0x0000, 0x1112, 0x010f, 0x2112, 0x010f,
            0x0200, 0x0001, 0x0003, 0x0000, 0x0005, 0x0000,
        };
        auto code = codeView(words, 2, 0);
        DexFrame frame;
        frame.registers = {0, 0};
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, 16, outcome);
        require(static_cast<bool>(status) && outcome.exit == DexInterpreterExit::Returned &&
                    outcome.result.kind == DexValueKind::Int32 && outcome.result.bits == 2u,
                "sparse-switch resolves key/target tables and branches from the switch opcode");
    }

    {
        // filled-new-array {v0, v1}, type@3 ; move-result-object v2 ; return-object v2.
        const uint16_t words[] = {0x2024, 3, 0x0010, 0x020c, 0x0211};
        auto code = codeView(words, 3, 0);
        DexFrame frame;
        frame.registers = {0x1111u, 0x2222u, 0};
        RecordingDelegate delegate;
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, &delegate, 12, outcome);
        require(static_cast<bool>(status) && delegate.arrayTypeIndex == 3 &&
                    delegate.arrayDexPc == 0 && delegate.arrayElements.size() == 2 &&
                    delegate.arrayElements[0].bits == 0x1111u &&
                    delegate.arrayElements[1].bits == 0x2222u,
                "filled-new-array allocates through the delegate and writes compact registers in order");
        require(outcome.result.kind == DexValueKind::ObjectReference &&
                    outcome.result.bits == delegate.nextArrayHandle,
                "filled-new-array exposes its array only through move-result-object");
    }

    {
        // filled-new-array/range {v1 .. v2}, type@4 ; move-result-object v0 ; return-object v0.
        const uint16_t words[] = {0x0225, 4, 1, 0x000c, 0x0011};
        auto code = codeView(words, 3, 0);
        DexFrame frame;
        frame.registers = {0, 0xaaaau, 0xbbbbu};
        RecordingDelegate delegate;
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, &delegate, 12, outcome);
        require(static_cast<bool>(status) && delegate.arrayTypeIndex == 4 &&
                    delegate.arrayElements.size() == 2 &&
                    delegate.arrayElements[0].bits == 0xaaaau &&
                    delegate.arrayElements[1].bits == 0xbbbbu &&
                    outcome.result.bits == delegate.nextArrayHandle,
                "filled-new-array/range preserves the contiguous source register order");
    }

    {
        // throw v0 escapes the method as a Java exception when no local handler matches.
        const uint16_t words[] = {0x0027};
        auto code = codeView(words, 1, 0);
        DexFrame frame;
        frame.registers = {0x1234u};
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, 4, outcome);
        require(static_cast<bool>(status) && outcome.exit == DexInterpreterExit::Threw &&
                    outcome.result.kind == DexValueKind::ObjectReference &&
                    outcome.result.bits == 0x1234u,
                "uncaught DEX throw exits with the original Throwable reference");
    }

    {
        // try { throw v0 } catch (...) { move-exception v1; return-object v1; }
        const uint16_t words[] = {0x0027, 0x000e, 0x010d, 0x0111};
        auto code = codeView(words, 2, 0);
        code.triesSize = 1;
        DexTryBlock block;
        block.startAddress = 0;
        block.instructionCount = 1;
        block.handlers.push_back({kDexCatchAllTypeIndex, 2});
        code.tryBlocks.push_back(block);
        DexFrame frame;
        frame.registers = {0xcafeu, 0};
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, 8, outcome);
        require(static_cast<bool>(status) && outcome.exit == DexInterpreterExit::Returned &&
                    outcome.result.kind == DexValueKind::ObjectReference &&
                    outcome.result.bits == 0xcafeu && frame.registers[1] == 0xcafeu,
                "catch-all routes throw to move-exception without replacing the Throwable");
    }

    {
        const uint16_t words[] = {0x000d, 0x000e};
        auto code = codeView(words, 1, 0);
        DexFrame frame;
        frame.registers = {0};
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, 4, outcome);
        require(!static_cast<bool>(status) && outcome.exit == DexInterpreterExit::InvalidInstruction,
                "move-exception is rejected outside an active catch handler");
    }

    {
        // A delegated callee throws; the caller catches at the invoke PC.
        const uint16_t words[] = {0x0071, 1, 0, 0x000e, 0x000d, 0x0011};
        auto code = codeView(words, 1, 0);
        code.triesSize = 1;
        DexTryBlock block;
        block.startAddress = 0;
        block.instructionCount = 3;
        block.handlers.push_back({kDexCatchAllTypeIndex, 4});
        code.tryBlocks.push_back(block);
        DexFrame frame;
        frame.registers = {0};
        RecordingDelegate delegate;
        delegate.nextStatus = core::Status::error(core::StatusCode::InvalidArgument,
                                                   "callee propagated Java exception");
        delegate.pendingException = 0xbeefu;
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, &delegate, 12, outcome);
        require(static_cast<bool>(status) && outcome.exit == DexInterpreterExit::Returned &&
                    outcome.result.kind == DexValueKind::ObjectReference &&
                    outcome.result.bits == 0xbeefu,
                "invoke consumes a callee pending exception and routes it through caller try metadata");
    }

    {
        // The same delegated exception escapes unchanged when the caller has no handler.
        const uint16_t words[] = {0x0071, 1, 0, 0x000e};
        auto code = codeView(words, 1, 0);
        DexFrame frame;
        frame.registers = {0};
        RecordingDelegate delegate;
        delegate.nextStatus = core::Status::error(core::StatusCode::InvalidArgument,
                                                   "callee propagated Java exception");
        delegate.pendingException = 0xabcd1234u;
        DexInterpreterOutcome outcome;
        const auto status = interpretDexCode(code, frame, &delegate, 8, outcome);
        require(static_cast<bool>(status) && outcome.exit == DexInterpreterExit::Threw &&
                    outcome.result.kind == DexValueKind::ObjectReference &&
                    outcome.result.bits == 0xabcd1234u,
                "uncaught delegated Java exception unwinds without becoming RuntimeError");
    }

    return 0;
}
