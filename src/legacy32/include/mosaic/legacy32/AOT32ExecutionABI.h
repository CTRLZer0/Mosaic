/*
 * Mosaic — AOT32 host execution ABI.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 runtime contract. No part of this execution ABI is
 * derived from LiveExec32, Dynarmic, unidbg, or another ARM execution backend.
 */
#pragma once

#include <cstddef>
#include <cstdint>

#include <mosaic/legacy32/AOT32IR.h>
#include <mosaic/legacy32/Arm32State.h>

namespace mosaic::legacy32 {

enum class AOT32RuntimeExitReason : uint32_t {
    None = 0,
    IndirectBranch = 1,
    IndirectCall = 2,
    SupervisorCall = 3,
    ObjectiveC = 4,
    Framework = 5,
    Fault = 6,
};

struct AOT32RuntimeExit {
    AOT32RuntimeExitReason reason = AOT32RuntimeExitReason::None;
    uint32_t boundaryPC = 0;
    uint32_t targetAddress = 0;
    uint32_t resumePC = 0;
    uint32_t immediate = 0;
    AOT32TargetMode targetMode = AOT32TargetMode::Arm;
};

// Translated code is entered through a shared trampoline using the normal
// AArch64 procedure-call ABI:
//   x0 = Arm32State*
//   x1 = AOT32RuntimeExit*
//   x2 = translated block body address
// The trampoline loads guest registers/NZCV and BRs to x2. Direct-linked guest
// blocks preserve x0/x1/x2 and host x30. Runtime boundaries spill guest state,
// fill AOT32RuntimeExit and RET to the original host caller.
struct AOT32ExecutionABI {
    static constexpr uint32_t kVersion = 1;

    static constexpr uint8_t kStatePointer = 0;
    static constexpr uint8_t kExitPointer = 1;
    static constexpr uint8_t kTargetBlockPointer = 2;

    static constexpr uint8_t kScratchOldFlags = 16;
    static constexpr uint8_t kScratchNewFlags = 17;
    static constexpr uint8_t kAppleReserved = 18;
    static constexpr uint8_t kGuestSP = 19;
    static constexpr uint8_t kGuestLR = 20;
    static constexpr uint8_t kScratchMask = 21;
    static constexpr uint8_t kCPSRShadow = 22;
    static constexpr uint8_t kHostLinkRegister = 30;
};

using AOT32EntryFunction = void (*)(Arm32State* state,
                                    AOT32RuntimeExit* exit,
                                    const void* targetBlock);

static_assert(sizeof(AOT32RuntimeExit) == 24);
static_assert(offsetof(Arm32State, sp) == 52);
static_assert(offsetof(Arm32State, lr) == 56);
static_assert(offsetof(Arm32State, pc) == 60);
static_assert(offsetof(Arm32State, cpsr) == 64);

}  // namespace mosaic::legacy32
