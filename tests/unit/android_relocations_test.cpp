/*
 * Mosaic — Android native relocation contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Synthetic RELA, RELR, APS2 and relocation-referenced symbol tests.
 * Changelog:
 * - 2026-09-01: initial native relocation decoder coverage.
 */
#include <mosaic/android/AndroidRelocations.h>

#include <cassert>
#include <cstdint>
#include <string>
#include <vector>

namespace {

constexpr uint64_t kBase = 0x10000;

void write16(std::vector<uint8_t>& bytes, size_t offset, uint16_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8u);
}

void write32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8u);
    bytes[offset + 2] = static_cast<uint8_t>(value >> 16u);
    bytes[offset + 3] = static_cast<uint8_t>(value >> 24u);
}

void write64(std::vector<uint8_t>& bytes, size_t offset, uint64_t value) {
    write32(bytes, offset, static_cast<uint32_t>(value));
    write32(bytes, offset + 4, static_cast<uint32_t>(value >> 32u));
}

void appendSleb(std::vector<uint8_t>& out, int64_t value) {
    bool more = true;
    while (more) {
        uint8_t byte = static_cast<uint8_t>(value) & 0x7fu;
        const bool signBit = (byte & 0x40u) != 0;
        value >>= 7;
        if ((value == 0 && !signBit) || (value == -1 && signBit)) {
            more = false;
        } else {
            byte |= 0x80u;
        }
        out.push_back(byte);
    }
}

}  // namespace

int main() {
    using namespace mosaic::android;

    std::vector<uint8_t> bytes(0x1000, 0);
    AndroidElfInfo elf;
    elf.loadSegments.push_back(AndroidElfLoadSegment{
        0, bytes.size(), kBase, bytes.size(), 0x1000, 0x6,
    });

    // Two ordinary RELA entries: one symbol relocation supported by the first
    // tier and one IFUNC relocation deliberately deferred to the native call gate.
    constexpr size_t relaOffset = 0x100;
    write64(bytes, relaOffset, kBase + 0x500);
    write64(bytes, relaOffset + 8,
            (uint64_t{1} << 32u) | kAArch64RelocationGlobDat);
    write64(bytes, relaOffset + 16, static_cast<uint64_t>(-4));
    write64(bytes, relaOffset + 24, kBase + 0x508);
    write64(bytes, relaOffset + 32, kAArch64RelocationIRelative);
    write64(bytes, relaOffset + 40, 0x20);
    elf.dynamic.relocationTables.push_back(AndroidElfRelocationTable{
        AndroidElfRelocationFormat::Rela, kBase + relaOffset, 48, 24, false,
    });

    // RELR emits one explicit relative target followed by two bitmap targets.
    constexpr size_t relrOffset = 0x150;
    write64(bytes, relrOffset, kBase + 0x540);
    write64(bytes, relrOffset + 8, uint64_t{1} | (uint64_t{1} << 1u) |
                                      (uint64_t{1} << 3u));
    elf.dynamic.relocationTables.push_back(AndroidElfRelocationTable{
        AndroidElfRelocationFormat::Relr, kBase + relrOffset, 16, 8, false,
    });

    // APS2: two RELATIVE relocations grouped by offset, r_info and addend.
    constexpr size_t aps2Offset = 0x180;
    std::vector<uint8_t> aps2 = {'A', 'P', 'S', '2'};
    appendSleb(aps2, 2);
    appendSleb(aps2, static_cast<int64_t>(kBase + 0x560));
    appendSleb(aps2, 2);
    appendSleb(aps2, 0x0f);
    appendSleb(aps2, 8);
    appendSleb(aps2, kAArch64RelocationRelative);
    appendSleb(aps2, 16);
    for (size_t index = 0; index < aps2.size(); ++index) {
        bytes[aps2Offset + index] = aps2[index];
    }
    elf.dynamic.relocationTables.push_back(AndroidElfRelocationTable{
        AndroidElfRelocationFormat::AndroidPackedRela,
        kBase + aps2Offset, aps2.size(), 0, false,
    });

    AndroidNativeRelocationSet decoded;
    assert(decodeAndroidNativeRelocations(bytes, elf, decoded));
    assert(decoded.relocations.size() == 7);
    assert(decoded.unsupportedTypes ==
           std::vector<uint32_t>({kAArch64RelocationIRelative}));
    assert(!decoded.readyToApply());

    const auto& glob = decoded.relocations[0];
    assert(glob.offset == kBase + 0x500);
    assert(glob.type == kAArch64RelocationGlobDat);
    assert(glob.symbolIndex == 1);
    assert(glob.hasExplicitAddend);
    assert(glob.addend == -4);

    assert(decoded.relocations[2].offset == kBase + 0x540);
    assert(decoded.relocations[2].type == kAArch64RelocationRelative);
    assert(decoded.relocations[3].offset == kBase + 0x548);
    assert(decoded.relocations[4].offset == kBase + 0x558);

    assert(decoded.relocations[5].offset == kBase + 0x568);
    assert(decoded.relocations[5].type == kAArch64RelocationRelative);
    assert(decoded.relocations[5].hasExplicitAddend);
    assert(decoded.relocations[5].addend == 16);
    assert(decoded.relocations[6].offset == kBase + 0x570);
    assert(decoded.relocations[6].addend == 16);

    // Dynamic symbol lookup uses only the requested index and file-backed
    // PT_LOAD bounds; it does not trust a hash-table supplied symbol count.
    constexpr size_t symbolOffset = 0x300;
    constexpr size_t stringOffset = 0x380;
    elf.dynamic.hasSymbolTable = true;
    elf.dynamic.symbolTableVirtualAddress = kBase + symbolOffset;
    elf.dynamic.symbolEntrySize = 24;
    elf.dynamic.hasStringTable = true;
    elf.dynamic.stringTableVirtualAddress = kBase + stringOffset;
    elf.dynamic.stringTableSize = 32;
    bytes[stringOffset] = 0;
    const std::string symbolName = "Java_com_example_Main_nativeRun";
    for (size_t index = 0; index < symbolName.size(); ++index) {
        bytes[stringOffset + 1 + index] = static_cast<uint8_t>(symbolName[index]);
    }
    bytes[stringOffset + 1 + symbolName.size()] = 0;

    const size_t symbolOne = symbolOffset + 24;
    write32(bytes, symbolOne, 1);
    bytes[symbolOne + 4] = static_cast<uint8_t>((1u << 4u) | 2u);
    bytes[symbolOne + 5] = 0;
    write16(bytes, symbolOne + 6, 1);
    write64(bytes, symbolOne + 8, kBase + 0x700);
    write64(bytes, symbolOne + 16, 32);

    AndroidElfDynamicSymbol symbol;
    assert(readAndroidElfDynamicSymbol(bytes, elf, 1, symbol));
    assert(symbol.index == 1);
    assert(symbol.name == symbolName);
    assert(symbol.binding == 1);
    assert(symbol.type == 2);
    assert(!symbol.undefined());
    assert(!symbol.weak());
    assert(symbol.value == kBase + 0x700);
    assert(symbol.size == 32);

    // Packed streams must not hide unparsed bytes after the advertised groups.
    AndroidElfInfo malformed = elf;
    malformed.dynamic.relocationTables.clear();
    bytes[aps2Offset + aps2.size()] = 0;
    malformed.dynamic.relocationTables.push_back(AndroidElfRelocationTable{
        AndroidElfRelocationFormat::AndroidPackedRela,
        kBase + aps2Offset, aps2.size() + 1, 0, false,
    });
    AndroidNativeRelocationSet rejected;
    const auto trailingStatus = decodeAndroidNativeRelocations(bytes, malformed, rejected);
    assert(!trailingStatus);
    assert(trailingStatus.code == mosaic::core::StatusCode::InvalidFormat);

    assert(isSupportedAndroidAArch64Relocation(kAArch64RelocationRelative));
    assert(isSupportedAndroidAArch64Relocation(kAArch64RelocationJumpSlot));
    assert(!isSupportedAndroidAArch64Relocation(kAArch64RelocationTlsDesc));
    assert(!isSupportedAndroidAArch64Relocation(kAArch64RelocationIRelative));
    return 0;
}
