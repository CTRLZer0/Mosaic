/*
 * Mosaic — ARM64e pointer authentication for translated guests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: "unsigned PAC" model used when AArch64 guests run through the
 * Dynarmic translator on a host without ARMv8.3 pointer authentication.
 *
 * Every pointer the loader materialises is left unsigned, so signing,
 * authenticating and stripping are all the identity and authenticated
 * branches/loads behave like their plain counterparts. The guest sees the
 * same control flow it would see on hardware with PAC disabled; it loses
 * only the integrity check, never a value. Native ARM64 hosts execute PAC
 * in hardware and do not use this model.
 *
 * Changelog:
 *   2026-12-13: Initial fetch-time rewriting and fallback emulation contract.
 */
#pragma once

#include <cstdint>
#include <optional>

#if !defined(MOSAIC_ENABLE_ARM64_DBT)
#define MOSAIC_ENABLE_ARM64_DBT 0
#endif

namespace mosaic::exec {

/// True when this build executes AArch64 guests through Dynarmic on a
/// non-ARM64 host, where ARM64e images are run with unsigned pointers.
[[nodiscard]] constexpr bool usesUnsignedPointerAuthentication() noexcept {
#if MOSAIC_ENABLE_ARM64_DBT && !(defined(__aarch64__) || defined(_M_ARM64))
    return true;
#else
    return false;
#endif
}

/// Rewrites one ARMv8.3 PAC instruction into its unsigned-model equivalent:
///   PAC*/AUT*/XPAC* (data-processing forms)  -> NOP
///   BRAA/BRAB(Z)                             -> BR  Xn
///   BLRAA/BLRAB(Z)                           -> BLR Xn
///   RETAA/RETAB                              -> RET
///   LDRAA/LDRAB                              -> LDR/LDUR/LDR pre-index when
///                                               the scaled offset fits
/// Hint-space forms (PACIASP, AUTIASP, XPACLRI, ...) already execute as NOP
/// and are returned unchanged, as is every non-PAC instruction and any
/// LDRAA/LDRAB whose offset needs pointerAuthenticationFallback().
[[nodiscard]] std::uint32_t rewritePointerAuthenticationInstruction(std::uint32_t instruction) noexcept;

/// Register access used by the fallback emulator. Register 31 is SP for the
/// base register of LDRA and for the modifier of PACGA, as in the ISA.
struct PointerAuthenticationRegisters {
    virtual ~PointerAuthenticationRegisters() = default;
    [[nodiscard]] virtual std::uint64_t get(std::uint32_t index) const = 0;
    virtual void set(std::uint32_t index, std::uint64_t value) = 0;
    [[nodiscard]] virtual std::uint64_t stackPointer() const = 0;
    virtual void setStackPointer(std::uint64_t value) = 0;
    /// Returns nullopt after reporting a guest memory fault.
    [[nodiscard]] virtual std::optional<std::uint64_t> load64(std::uint64_t address) = 0;
};

enum class PointerAuthenticationFallback {
    NotPointerAuthentication,  ///< Caller must handle the instruction itself.
    Executed,                  ///< Registers updated; continue at PC + 4.
    Faulted,                   ///< A guest memory access failed.
};

/// Emulates the PAC instructions that cannot be rewritten into one plain
/// instruction: LDRAA/LDRAB with out-of-range offsets and PACGA.
[[nodiscard]] PointerAuthenticationFallback pointerAuthenticationFallback(
    std::uint32_t instruction, PointerAuthenticationRegisters& registers);

}  // namespace mosaic::exec
