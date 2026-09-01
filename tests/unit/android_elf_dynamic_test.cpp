/*
 * Mosaic — Android ELF dynamic metadata contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Synthetic ELF coverage for symbols, RELA/RELR, Android packed
 *         relocations, PLT relocation metadata and native initializers.
 * Changelog:
 * - 2026-09-01: initial dynamic relocation metadata coverage.
 */
#include <mosaic/android/AndroidElf.h>

#include <cassert>
#include <cstdint>
#include <vector>

namespace {

constexpr uint64_t kBase = 0x10000;
constexpr size_t kDynamicOffset = 0x100;
constexpr size_t kStringOffset = 0x300;
constexpr size_t kSymbolOffset = 0x340;
constexpr size_t kRelaOffset = 0x380;
constexpr size_t kRelrOffset = 0x3a0;
constexpr size_t kAndroidRelaOffset = 0x3c0;
constexpr size_t kPltOffset = 0x3e0;
constexpr size_t kInitArrayOffset = 0x420;
constexpr size_t kFileSize = 0x800;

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

void writeDynamic(std::vector<uint8_t>& bytes, size_t& offset,
                  int64_t tag, uint64_t value) {
    write64(bytes, offset, static_cast<uint64_t>(tag));
    write64(bytes, offset + 8, value);
    offset += 16;
}

std::vector<uint8_t> makeDynamicElf(uint64_t relrEntrySize = 8,
                                    uint64_t pltFormat = 7) {
    std::vector<uint8_t> bytes(kFileSize, 0);
    bytes[0] = 0x7f;
    bytes[1] = 'E';
    bytes[2] = 'L';
    bytes[3] = 'F';
    bytes[4] = 2;
    bytes[5] = 1;
    bytes[6] = 1;
    write16(bytes, 16, 3);
    write16(bytes, 18, 183);
    write32(bytes, 20, 1);
    write64(bytes, 32, 64);
    write16(bytes, 52, 64);
    write16(bytes, 54, 56);
    write16(bytes, 56, 2);

    size_t ph = 64;
    write32(bytes, ph, 1);
    write32(bytes, ph + 4, 5);
    write64(bytes, ph + 8, 0);
    write64(bytes, ph + 16, kBase);
    write64(bytes, ph + 24, kBase);
    write64(bytes, ph + 32, kFileSize);
    write64(bytes, ph + 40, kFileSize);
    write64(bytes, ph + 48, 0x1000);

    ph += 56;
    write32(bytes, ph, 2);
    write32(bytes, ph + 4, 4);
    write64(bytes, ph + 8, kDynamicOffset);
    write64(bytes, ph + 16, kBase + kDynamicOffset);
    write64(bytes, ph + 24, kBase + kDynamicOffset);

    size_t dyn = kDynamicOffset;
    writeDynamic(bytes, dyn, 5, kBase + kStringOffset);
    writeDynamic(bytes, dyn, 10, 16);
    writeDynamic(bytes, dyn, 6, kBase + kSymbolOffset);
    writeDynamic(bytes, dyn, 11, 24);
    writeDynamic(bytes, dyn, 7, kBase + kRelaOffset);
    writeDynamic(bytes, dyn, 8, 24);
    writeDynamic(bytes, dyn, 9, 24);
    writeDynamic(bytes, dyn, 36, kBase + kRelrOffset);
    writeDynamic(bytes, dyn, 35, 8);
    writeDynamic(bytes, dyn, 37, relrEntrySize);
    writeDynamic(bytes, dyn, 0x60000011, kBase + kAndroidRelaOffset);
    writeDynamic(bytes, dyn, 0x60000012, 8);
    writeDynamic(bytes, dyn, 23, kBase + kPltOffset);
    writeDynamic(bytes, dyn, 2, 24);
    writeDynamic(bytes, dyn, 20, pltFormat);
    writeDynamic(bytes, dyn, 12, kBase + 0x80);
    writeDynamic(bytes, dyn, 25, kBase + kInitArrayOffset);
    writeDynamic(bytes, dyn, 27, 8);
    writeDynamic(bytes, dyn, 0, 0);

    const size_t dynamicSize = dyn - kDynamicOffset;
    write64(bytes, 64 + 56 + 32, dynamicSize);
    write64(bytes, 64 + 56 + 40, dynamicSize);

    bytes[kStringOffset] = 0;
    bytes[kStringOffset + 1] = 's';
    bytes[kStringOffset + 2] = 'y';
    bytes[kStringOffset + 3] = 'm';
    bytes[kStringOffset + 4] = 0;

    // Packed Android tables use the APS2 stream format. The inspector only
    // bounds/classifies the stream; decoding happens in the relocation layer.
    bytes[kAndroidRelaOffset] = 'A';
    bytes[kAndroidRelaOffset + 1] = 'P';
    bytes[kAndroidRelaOffset + 2] = 'S';
    bytes[kAndroidRelaOffset + 3] = '2';
    return bytes;
}

}  // namespace

int main() {
    using namespace mosaic::android;

    AndroidElfInfo info;
    const auto image = makeDynamicElf();
    assert(inspectAndroidElf(image, info));
    assert(info.hasDynamicTable);
    assert(info.dynamic.hasStringTable);
    assert(info.dynamic.stringTableVirtualAddress == kBase + kStringOffset);
    assert(info.dynamic.stringTableSize == 16);
    assert(info.dynamic.hasSymbolTable);
    assert(info.dynamic.symbolTableVirtualAddress == kBase + kSymbolOffset);
    assert(info.dynamic.symbolEntrySize == 24);
    assert(info.dynamic.hasInit);
    assert(info.dynamic.initVirtualAddress == kBase + 0x80);
    assert(info.dynamic.hasInitArray);
    assert(info.dynamic.initArrayVirtualAddress == kBase + kInitArrayOffset);
    assert(info.dynamic.initArraySize == 8);
    assert(info.dynamic.relocationTables.size() == 4);

    const auto& rela = info.dynamic.relocationTables[0];
    assert(rela.format == AndroidElfRelocationFormat::Rela);
    assert(rela.virtualAddress == kBase + kRelaOffset);
    assert(rela.size == 24);
    assert(rela.entrySize == 24);
    assert(!rela.procedureLinkageTable);

    const auto& relr = info.dynamic.relocationTables[1];
    assert(relr.format == AndroidElfRelocationFormat::Relr);
    assert(relr.entrySize == 8);

    const auto& packed = info.dynamic.relocationTables[2];
    assert(packed.format == AndroidElfRelocationFormat::AndroidPackedRela);
    assert(packed.entrySize == 0);

    const auto& plt = info.dynamic.relocationTables[3];
    assert(plt.format == AndroidElfRelocationFormat::Rela);
    assert(plt.procedureLinkageTable);
    assert(plt.entrySize == 24);

    AndroidElfInfo invalidRelr;
    const auto invalidRelrImage = makeDynamicElf(16);
    const auto relrStatus = inspectAndroidElf(invalidRelrImage, invalidRelr);
    assert(!relrStatus);
    assert(relrStatus.code == mosaic::core::StatusCode::InvalidFormat);

    AndroidElfInfo invalidPlt;
    const auto invalidPltImage = makeDynamicElf(8, 0xdead);
    const auto pltStatus = inspectAndroidElf(invalidPltImage, invalidPlt);
    assert(!pltStatus);
    assert(pltStatus.code == mosaic::core::StatusCode::Unsupported);

    return 0;
}
