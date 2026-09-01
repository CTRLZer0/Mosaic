/*
 * Mosaic — cross-architecture translation profiles.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: separates guest ISA, executable format and userspace ABI so the
 * x86-64 translator can serve Darwin first without baking Mach-O semantics
 * into the instruction backend.
 */
#pragma once

#include <array>
#include <cstdint>

#include <mosaic/core/Status.h>

namespace mosaic::dbt {

enum class GuestISA : uint8_t {
    X86_64 = 1,
};

enum class HostISA : uint8_t {
    AArch64 = 1,
};

enum class GuestBinaryFormat : uint8_t {
    MachO64 = 1,
    ELF64 = 2,
};

enum class GuestABI : uint8_t {
    DarwinX86_64 = 1,
    LinuxX86_64 = 2,
};

enum class X86Register : uint8_t {
    RAX = 0,
    RCX,
    RDX,
    RBX,
    RSP,
    RBP,
    RSI,
    RDI,
    R8,
    R9,
    R10,
    R11,
    R12,
    R13,
    R14,
    R15,
    None = 0xff,
};

struct TranslationProfile {
    GuestISA guestISA = GuestISA::X86_64;
    HostISA hostISA = HostISA::AArch64;
    GuestBinaryFormat binaryFormat = GuestBinaryFormat::MachO64;
    GuestABI guestABI = GuestABI::DarwinX86_64;

    static TranslationProfile darwinX86_64ToAArch64();
    static TranslationProfile linuxX86_64ToAArch64();
};

struct RegisterAssignment {
    // Indexed by X86Register RAX..R15. Values are AArch64 X-register numbers.
    std::array<uint8_t, 16> gpr{};
    uint8_t guestStackRegister = 0xff;
};

core::Status registerAssignmentFor(const TranslationProfile& profile,
                                   RegisterAssignment& out);

}  // namespace mosaic::dbt
