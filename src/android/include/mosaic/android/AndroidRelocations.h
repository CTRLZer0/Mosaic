/*
 * Mosaic — experimental Android native relocations.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bounded decoding of AArch64 ELF REL/RELA/RELR and Android APS2
 *         packed relocation streams prior to symbol resolution/application.
 * Changelog:
 * - 2026-09-01: initial relocation and referenced-symbol contract.
 */
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <mosaic/android/AndroidElf.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

inline constexpr uint32_t kAArch64RelocationNone = 0;
inline constexpr uint32_t kAArch64RelocationAbs64 = 257;
inline constexpr uint32_t kAArch64RelocationCopy = 1024;
inline constexpr uint32_t kAArch64RelocationGlobDat = 1025;
inline constexpr uint32_t kAArch64RelocationJumpSlot = 1026;
inline constexpr uint32_t kAArch64RelocationRelative = 1027;
inline constexpr uint32_t kAArch64RelocationTlsDtpRel64 = 1028;
inline constexpr uint32_t kAArch64RelocationTlsDtpMod64 = 1029;
inline constexpr uint32_t kAArch64RelocationTlsTpRel64 = 1030;
inline constexpr uint32_t kAArch64RelocationTlsDesc = 1031;
inline constexpr uint32_t kAArch64RelocationIRelative = 1032;

struct AndroidNativeRelocation {
    uint64_t offset = 0;
    uint32_t type = 0;
    uint32_t symbolIndex = 0;
    int64_t addend = 0;
    bool hasExplicitAddend = false;
    bool procedureLinkageTable = false;
};

struct AndroidElfDynamicSymbol {
    uint32_t index = 0;
    std::string name;
    uint64_t value = 0;
    uint64_t size = 0;
    uint16_t sectionIndex = 0;
    uint8_t binding = 0;
    uint8_t type = 0;
    uint8_t visibility = 0;

    [[nodiscard]] bool undefined() const noexcept { return sectionIndex == 0; }
    [[nodiscard]] bool weak() const noexcept { return binding == 2; }
};

struct AndroidNativeRelocationSet {
    std::vector<AndroidNativeRelocation> relocations;
    std::vector<uint32_t> unsupportedTypes;

    [[nodiscard]] bool readyToApply() const noexcept {
        return unsupportedTypes.empty();
    }
};

/// True for the first relocation tier Mosaic can resolve without TLS or IFUNC
/// execution. IRELATIVE is deliberately excluded until resolver execution is
/// sandboxed behind the native/JNI call gate.
bool isSupportedAndroidAArch64Relocation(uint32_t type);

/// Decodes every relocation table exposed by inspectAndroidElf(). Targets are
/// checked against PT_LOAD memory, output is bounded, and APS2 streams must be
/// canonical enough to consume exactly the declared relocation count.
core::Status decodeAndroidNativeRelocations(std::span<const uint8_t> bytes,
                                            const AndroidElfInfo& elf,
                                            AndroidNativeRelocationSet& out);

/// Reads one relocation-referenced dynamic symbol. This avoids trusting a hash
/// table supplied count: the requested index must map a complete Elf64_Sym
/// through file-backed PT_LOAD data and its name must stay inside DT_STRTAB.
core::Status readAndroidElfDynamicSymbol(std::span<const uint8_t> bytes,
                                         const AndroidElfInfo& elf,
                                         uint32_t symbolIndex,
                                         AndroidElfDynamicSymbol& out);

}  // namespace mosaic::android
