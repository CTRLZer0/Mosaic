/*
 * Mosaic — cross-architecture translation profiles.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslationProfile.h>

#include <cstddef>

namespace mosaic::dbt {

TranslationProfile TranslationProfile::darwinX86_64ToAArch64() {
    return {GuestISA::X86_64, HostISA::AArch64,
            GuestBinaryFormat::MachO64, GuestABI::DarwinX86_64};
}

TranslationProfile TranslationProfile::linuxX86_64ToAArch64() {
    return {GuestISA::X86_64, HostISA::AArch64,
            GuestBinaryFormat::ELF64, GuestABI::LinuxX86_64};
}

core::Status registerAssignmentFor(const TranslationProfile& profile,
                                   RegisterAssignment& out) {
    if (profile.guestISA != GuestISA::X86_64 ||
        profile.hostISA != HostISA::AArch64) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "translation profile is not x86-64 to AArch64");
    }

    if (profile.guestABI == GuestABI::DarwinX86_64) {
        // Rosetta's AOT ABI keeps the sixteen x86-64 GPRs in X0-X15 in
        // architectural register order. Mosaic treats this as a profile-owned
        // ABI contract rather than making the decoder depend on it.
        for (uint8_t index = 0; index < out.gpr.size(); ++index) {
            out.gpr[index] = index;
        }
        out.guestStackRegister = out.gpr[static_cast<size_t>(X86Register::RSP)];
        return core::Status::ok();
    }

    // Keep Linux as an explicit profile from day one, but do not silently
    // claim a register/runtime ABI before that personality is implemented and
    // validated independently.
    return core::Status::error(core::StatusCode::Unsupported,
                               "Linux x86-64 runtime ABI is not implemented yet");
}

}  // namespace mosaic::dbt
