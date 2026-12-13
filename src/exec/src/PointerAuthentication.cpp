/*
 * Mosaic — ARM64e pointer authentication for translated guests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/PointerAuthentication.h>

namespace mosaic::exec {
namespace {

constexpr std::uint32_t kNop = 0xD503201FU;
constexpr std::uint32_t kRet = 0xD65F03C0U;

[[nodiscard]] constexpr std::uint32_t rn(std::uint32_t instruction) noexcept {
    return (instruction >> 5U) & 31U;
}
[[nodiscard]] constexpr std::uint32_t rd(std::uint32_t instruction) noexcept {
    return instruction & 31U;
}

[[nodiscard]] constexpr bool isLoadAuthenticated(std::uint32_t instruction) noexcept {
    // LDRAA/LDRAB: 11111000 M S 1 imm9 W 1 Rn Rt
    return (instruction & 0xFF200400U) == 0xF8200400U;
}

/// Byte offset of LDRAA/LDRAB: sign-extended S:imm9, scaled by 8.
[[nodiscard]] constexpr std::int64_t loadAuthenticatedOffset(std::uint32_t instruction) noexcept {
    const std::uint32_t imm10 = (((instruction >> 22U) & 1U) << 9U) | ((instruction >> 12U) & 0x1FFU);
    const std::int64_t signedImm = (imm10 & 0x200U) != 0
        ? static_cast<std::int64_t>(imm10) - 1024
        : static_cast<std::int64_t>(imm10);
    return signedImm * 8;
}

[[nodiscard]] constexpr bool isPacGa(std::uint32_t instruction) noexcept {
    // PACGA Xd, Xn, Xm|SP: 10011010110 Rm 001100 Rn Rd
    return (instruction & 0xFFE0FC00U) == 0x9AC03000U;
}

}  // namespace

std::uint32_t rewritePointerAuthenticationInstruction(std::uint32_t instruction) noexcept {
    // PACIA/PACIB/PACDA/PACDB/AUTIA/AUTIB/AUTDA/AUTDB (+Z forms):
    // 110110101100000100 Z op3 Rn Rd. Unsigned pointers make each one the
    // identity on Rd.
    if ((instruction & 0xFFFFC000U) == 0xDAC10000U) return kNop;
    // XPACI/XPACD: 110110101100000101000 D 11111 Rd.
    if ((instruction & 0xFFFFFBE0U) == 0xDAC143E0U) return kNop;
    // BRAA/BRAAZ/BRAB/BRABZ: 1101011 Z 0001111100001 M Rn Rm.
    if ((instruction & 0xFEFFF800U) == 0xD61F0800U) return 0xD61F0000U | (rn(instruction) << 5U);
    // BLRAA/BLRAAZ/BLRAB/BLRABZ: 1101011 Z 0011111100001 M Rn Rm.
    if ((instruction & 0xFEFFF800U) == 0xD63F0800U) return 0xD63F0000U | (rn(instruction) << 5U);
    // RETAA/RETAB: 1101011001011111 00001 M 11111 11111.
    if ((instruction & 0xFFFFFBFFU) == 0xD65F0BFFU) return kRet;

    if (isLoadAuthenticated(instruction)) {
        const std::int64_t offset = loadAuthenticatedOffset(instruction);
        const std::uint32_t base = rn(instruction) << 5U;
        const std::uint32_t target = rd(instruction);
        const bool writeback = ((instruction >> 11U) & 1U) != 0;
        if (!writeback) {
            if (offset >= 0 && offset / 8 < 4096)
                return 0xF9400000U | (static_cast<std::uint32_t>(offset / 8) << 10U) | base | target;
            if (offset >= -256)
                return 0xF8400000U | ((static_cast<std::uint32_t>(offset) & 0x1FFU) << 12U) | base |
                       target;
        } else if (offset >= -256 && offset <= 255) {
            return 0xF8400C00U | ((static_cast<std::uint32_t>(offset) & 0x1FFU) << 12U) | base | target;
        }
    }
    return instruction;
}

PointerAuthenticationFallback pointerAuthenticationFallback(std::uint32_t instruction,
                                                            PointerAuthenticationRegisters& registers) {
    if (isLoadAuthenticated(instruction)) {
        const std::uint32_t base = rn(instruction);
        const std::uint32_t target = rd(instruction);
        const std::uint64_t baseValue = base == 31U ? registers.stackPointer() : registers.get(base);
        const std::uint64_t address =
            baseValue + static_cast<std::uint64_t>(loadAuthenticatedOffset(instruction));
        const auto value = registers.load64(address);
        if (!value.has_value()) return PointerAuthenticationFallback::Faulted;
        if (((instruction >> 11U) & 1U) != 0) {
            if (base == 31U) registers.setStackPointer(address);
            else registers.set(base, address);
        }
        if (target != 31U) registers.set(target, *value);
        return PointerAuthenticationFallback::Executed;
    }
    if (isPacGa(instruction)) {
        // The generic MAC only has to be deterministic for one process: code
        // computes and later compares it, it never decodes it.
        const std::uint32_t modifierIndex = (instruction >> 16U) & 31U;
        const std::uint64_t value = registers.get(rn(instruction));
        const std::uint64_t modifier =
            modifierIndex == 31U ? registers.stackPointer() : registers.get(modifierIndex);
        std::uint64_t mixed = value ^ (modifier * 0x9E3779B97F4A7C15ULL);
        mixed ^= mixed >> 29U;
        mixed *= 0xBF58476D1CE4E5B9ULL;
        mixed ^= mixed >> 32U;
        if (rd(instruction) != 31U) registers.set(rd(instruction), mixed & 0xFFFFFFFF00000000ULL);
        return PointerAuthenticationFallback::Executed;
    }
    return PointerAuthenticationFallback::NotPointerAuthentication;
}

}  // namespace mosaic::exec
