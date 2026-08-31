/*
 * Mosaic — experimental Android ELF tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Synthetic ELF64/AArch64 shared-object coverage for load-segment and
 *         DT_NEEDED/DT_SONAME validation.
 * Changelog:
 * - 2026-08-31: initial Android ELF inspection tests.
 */
#include <mosaic/android/AndroidElf.h>

#include <cassert>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {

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

void writeDynamic(std::vector<uint8_t>& bytes, size_t offset, int64_t tag, uint64_t value) {
    write64(bytes, offset, static_cast<uint64_t>(tag));
    write64(bytes, offset + 8, value);
}

std::vector<uint8_t> makeElf(std::string_view dependency = "libc.so", bool textRel = false) {
    constexpr uint64_t base = 0x10000;
    constexpr size_t dynamicOffset = 0xb0;
    constexpr size_t stringOffset = 0x130;

    const std::string soname = "libguest.so";
    std::string strings = soname;
    strings.push_back('\0');
    const uint64_t neededOffset = strings.size();
    strings.append(dependency);
    strings.push_back('\0');

    const size_t dynamicEntries = textRel ? 6 : 5;
    const size_t dynamicSize = dynamicEntries * 16;
    const size_t fileSize = 0x180;
    assert(dynamicOffset + dynamicSize <= stringOffset);
    assert(stringOffset + strings.size() <= fileSize);

    std::vector<uint8_t> bytes(fileSize, 0);
    bytes[0] = 0x7f;
    bytes[1] = 'E';
    bytes[2] = 'L';
    bytes[3] = 'F';
    bytes[4] = 2;  // ELFCLASS64
    bytes[5] = 1;  // little endian
    bytes[6] = 1;  // current version
    bytes[7] = 0;  // System V ABI; Android accepts the generic ABI tag
    write16(bytes, 16, 3);    // ET_DYN
    write16(bytes, 18, 183);  // EM_AARCH64
    write32(bytes, 20, 1);
    write64(bytes, 24, 0);
    write64(bytes, 32, 64);   // e_phoff
    write64(bytes, 40, 0);
    write32(bytes, 48, 0);
    write16(bytes, 52, 64);
    write16(bytes, 54, 56);
    write16(bytes, 56, 2);
    write16(bytes, 58, 0);
    write16(bytes, 60, 0);
    write16(bytes, 62, 0);

    // PT_LOAD: map the complete fixture at `base`.
    size_t ph = 64;
    write32(bytes, ph, 1);
    write32(bytes, ph + 4, 5);  // R|X
    write64(bytes, ph + 8, 0);
    write64(bytes, ph + 16, base);
    write64(bytes, ph + 24, base);
    write64(bytes, ph + 32, fileSize);
    write64(bytes, ph + 40, fileSize);
    write64(bytes, ph + 48, 0x1000);

    // PT_DYNAMIC lives inside the load segment.
    ph += 56;
    write32(bytes, ph, 2);
    write32(bytes, ph + 4, 6);  // R|W
    write64(bytes, ph + 8, dynamicOffset);
    write64(bytes, ph + 16, base + dynamicOffset);
    write64(bytes, ph + 24, base + dynamicOffset);
    write64(bytes, ph + 32, dynamicSize);
    write64(bytes, ph + 40, dynamicSize);
    write64(bytes, ph + 48, 8);

    size_t dyn = dynamicOffset;
    writeDynamic(bytes, dyn, 5, base + stringOffset); dyn += 16;  // DT_STRTAB
    writeDynamic(bytes, dyn, 10, strings.size()); dyn += 16;      // DT_STRSZ
    writeDynamic(bytes, dyn, 14, 0); dyn += 16;                   // DT_SONAME
    writeDynamic(bytes, dyn, 1, neededOffset); dyn += 16;         // DT_NEEDED
    if (textRel) {
        writeDynamic(bytes, dyn, 22, 0); dyn += 16;                // DT_TEXTREL
    }
    writeDynamic(bytes, dyn, 0, 0);                               // DT_NULL

    std::copy(strings.begin(), strings.end(), bytes.begin() + stringOffset);
    return bytes;
}

}  // namespace

int main() {
    using namespace mosaic::android;

    const auto valid = makeElf();
    AndroidElfInfo info;
    assert(inspectAndroidElf(valid, info));
    assert(info.positionIndependent);
    assert(info.hasDynamicTable);
    assert(info.loadSegments.size() == 1);
    assert(info.soname == "libguest.so");
    assert(info.neededLibraries.size() == 1);
    assert(info.neededLibraries[0] == "libc.so");
    assert(!info.requestsTextRelocations);

    const auto textRel = makeElf("liblog.so", true);
    AndroidElfInfo textRelInfo;
    assert(inspectAndroidElf(textRel, textRelInfo));
    assert(textRelInfo.requestsTextRelocations);
    assert(textRelInfo.neededLibraries[0] == "liblog.so");

    const auto unsafe = makeElf("../evil.so");
    AndroidElfInfo unsafeInfo;
    const auto unsafeStatus = inspectAndroidElf(unsafe, unsafeInfo);
    assert(!unsafeStatus);
    assert(unsafeStatus.code == mosaic::core::StatusCode::IntegrityFailure);

    auto wrongArchitecture = valid;
    write16(wrongArchitecture, 18, 62);  // EM_X86_64
    AndroidElfInfo wrongArchitectureInfo;
    const auto architectureStatus = inspectAndroidElf(wrongArchitecture, wrongArchitectureInfo);
    assert(!architectureStatus);
    assert(architectureStatus.code == mosaic::core::StatusCode::Unsupported);

    return 0;
}
