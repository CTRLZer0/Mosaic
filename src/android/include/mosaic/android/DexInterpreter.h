/*
 * Mosaic — experimental DEX interpreter contract.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Baseline register-based Dalvik/DEX interpreter state and execution
 *         contract. Semantics are modelled from AOSP ART's interpreter design
 *         without importing ART's VM/JIT/GC runtime.
 * AOSP reference: platform/art/runtime/interpreter, platform/art/libdexfile/dex.
 * Changelog:
 * - 2026-08-31: delegate const-string and new-instance object creation semantics.
 * - 2026-08-31: delegate invoke-* dispatch through a runtime-neutral semantic boundary.
 * - 2026-08-31: initial register frame, decoder and baseline interpreter API.
 */
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::android {

/// DEX registers are 32-bit slots; wide values occupy two adjacent registers.
using DexRegister = uint32_t;

struct DexCodeItemView {
    uint16_t registersSize = 0;
    uint16_t insSize = 0;
    uint16_t outsSize = 0;
    uint16_t triesSize = 0;
    uint32_t debugInfoOffset = 0;
    std::span<const uint16_t> instructions;
};

struct DexFrame {
    std::vector<DexRegister> registers;
    uint32_t dexPc = 0;  // measured in 16-bit code units, matching DEX/AOSP semantics.
};

enum class DexValueKind : uint8_t {
    Void,
    Int32,
    Wide64,
    ObjectReference,
};

struct DexResult {
    DexValueKind kind = DexValueKind::Void;
    uint64_t bits = 0;
};

enum class DexInvokeKind : uint8_t {
    Virtual,
    Super,
    Direct,
    Static,
    Interface,
};

/// Fully decoded invoke-* request. `argumentWords` are the raw 32-bit Dalvik
/// register words in call order; wide arguments therefore occupy two entries.
/// The span is valid only for the duration of `DexInterpreterDelegate::invoke`.
struct DexInvokeRequest {
    DexInvokeKind kind = DexInvokeKind::Virtual;
    uint32_t methodIndex = 0;
    uint32_t dexPc = 0;
    std::span<const DexRegister> argumentWords;
};

struct DexStringRequest {
    uint32_t stringIndex = 0;
    uint32_t dexPc = 0;
};

struct DexTypeRequest {
    uint32_t typeIndex = 0;
    uint32_t dexPc = 0;
};

/// Runtime-neutral semantic boundary for operations that require class/string
/// metadata or leave the current method. Android object storage, framework
/// dispatch and JNI remain above the opcode engine.
class DexInterpreterDelegate {
public:
    virtual ~DexInterpreterDelegate() = default;

    virtual core::Status invoke(const DexInvokeRequest& request,
                                DexResult& result) = 0;

    virtual core::Status loadString(const DexStringRequest&,
                                    DexRegister&) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "DEX string resolution is not implemented by runtime delegate");
    }

    virtual core::Status newInstance(const DexTypeRequest&,
                                     DexRegister&) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "DEX object allocation is not implemented by runtime delegate");
    }
};

enum class DexInterpreterExit : uint8_t {
    Returned,
    UnhandledOpcode,
    InvalidInstruction,
    RuntimeError,
    StepLimitExceeded,
};

struct DexInterpreterOutcome {
    DexInterpreterExit exit = DexInterpreterExit::InvalidInstruction;
    DexResult result;
    uint32_t dexPc = 0;
    uint8_t opcode = 0;
};

/// Parses a standard DEX code_item from a validated DEX image. CompactDex and
/// DEX v041 containers are intentionally outside this first interpreter path.
core::Status parseDexCodeItem(std::span<const uint8_t> dex,
                              uint32_t codeItemOffset,
                              DexCodeItemView& out);

/// Executes the baseline opcode subset and delegates semantic operations when
/// a delegate is supplied. A missing delegate keeps those opcodes unsupported,
/// preserving fail-closed behavior for self-contained interpreter use.
core::Status interpretDexCode(const DexCodeItemView& code,
                              DexFrame& frame,
                              DexInterpreterDelegate* delegate,
                              uint64_t maxSteps,
                              DexInterpreterOutcome& out);

/// Compatibility overload for self-contained methods with no external calls.
core::Status interpretDexCode(const DexCodeItemView& code,
                              DexFrame& frame,
                              uint64_t maxSteps,
                              DexInterpreterOutcome& out);

}  // namespace mosaic::android
