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

    mosaic::android::DexInvokeKind kind = mosaic::android::DexInvokeKind::Virtual;
    uint32_t methodIndex = 0;
    uint32_t dexPc = 0;
    std::vector<mosaic::android::DexRegister> arguments;
    mosaic::android::DexResult nextResult;
    mosaic::core::Status nextStatus = mosaic::core::Status::ok();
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

    return 0;
}
