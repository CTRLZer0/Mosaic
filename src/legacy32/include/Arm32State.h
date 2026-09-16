/*
 * Mosaic — legacy iOS ARM32 runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: architecture-neutral representation of the ARMv7 user CPU state.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace mosaic::legacy32 {

struct Arm32State {
    std::array<uint32_t, 13> r{};
    uint32_t sp = 0;
    uint32_t lr = 0;
    uint32_t pc = 0;
    uint32_t cpsr = 0;
    // Dynarmic exposes the architectural S0-S63 bank as 64 32-bit words.
    // Keeping it in the runtime state is required at host-call boundaries for
    // Apple's ARMv7 VFP calling convention (CGFloat/math arguments and returns).
    std::array<uint32_t, 64> ext{};
    uint32_t fpscr = 0;
    // ARMv7 user TLS registers are architectural thread state. Darwin libpthread
    // uses TPIDRURW/TPIDRURO for per-thread runtime data, so cooperative guest
    // context switches must preserve them just like GPR/VFP state.
    uint32_t tpidrurw = 0;
    uint32_t tpidruro = 0;

    uint32_t& registerValue(size_t index) {
        if (index < r.size()) return r[index];
        if (index == 13) return sp;
        if (index == 14) return lr;
        return pc;
    }

    const uint32_t& registerValue(size_t index) const {
        if (index < r.size()) return r[index];
        if (index == 13) return sp;
        if (index == 14) return lr;
        return pc;
    }

    bool thumb() const { return (cpsr & (1U << 5U)) != 0; }
    void setThumb(bool enabled) {
        if (enabled) cpsr |= (1U << 5U);
        else cpsr &= ~(1U << 5U);
    }

    uint32_t syscallNumberRaw() const { return r[12]; }
    int32_t syscallNumber() const { return static_cast<int32_t>(r[12]); }
    uint32_t argument(size_t index) const { return index < 4 ? r[index] : 0; }
};

static_assert(sizeof(Arm32State) == 84 * sizeof(uint32_t));

}  // namespace mosaic::legacy32
