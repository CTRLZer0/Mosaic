/*
 * Mosaic — experimental Android DEX tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Contract coverage for classic DEX header, checksum and section bounds.
 * Changelog:
 * - 2026-08-31: initial DEX verifier tests.
 */
#include <mosaic/android/DexFile.h>

#include <zlib.h>

#include <cassert>
#include <cstdint>
#include <vector>

namespace {

void write32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8u);
    bytes[offset + 2] = static_cast<uint8_t>(value >> 16u);
    bytes[offset + 3] = static_cast<uint8_t>(value >> 24u);
}

uint32_t checksum(std::span<const uint8_t> bytes) {
    return static_cast<uint32_t>(adler32(
        adler32(0L, Z_NULL, 0), reinterpret_cast<const Bytef*>(bytes.data()),
        static_cast<uInt>(bytes.size())));
}

std::vector<uint8_t> makeMinimalDex(std::string_view version = "039") {
    assert(version.size() == 3);
    std::vector<uint8_t> bytes(0x70, 0);
    bytes[0] = 'd';
    bytes[1] = 'e';
    bytes[2] = 'x';
    bytes[3] = '\n';
    bytes[4] = static_cast<uint8_t>(version[0]);
    bytes[5] = static_cast<uint8_t>(version[1]);
    bytes[6] = static_cast<uint8_t>(version[2]);
    bytes[7] = 0;
    write32(bytes, 32, static_cast<uint32_t>(bytes.size()));
    write32(bytes, 36, 0x70);
    write32(bytes, 40, 0x12345678u);
    write32(bytes, 8, checksum(std::span<const uint8_t>(bytes).subspan(12)));
    return bytes;
}

}  // namespace

int main() {
    using namespace mosaic::android;

    auto valid = makeMinimalDex();
    DexFileInfo info;
    assert(inspectDex(valid, info));
    assert(info.version == "039");
    assert(info.fileSize == 0x70);
    assert(info.checksumVerified);
    assert(info.stringCount == 0);
    assert(info.classCount == 0);

    auto badChecksum = valid;
    badChecksum[20] ^= 0x5a;
    DexFileInfo badChecksumInfo;
    const auto checksumStatus = inspectDex(badChecksum, badChecksumInfo);
    assert(!checksumStatus);
    assert(checksumStatus.code == mosaic::core::StatusCode::IntegrityFailure);

    auto overlappingHeader = makeMinimalDex();
    write32(overlappingHeader, 56, 1);  // string_ids_size
    write32(overlappingHeader, 60, 4);  // points into DEX header
    write32(overlappingHeader, 8,
            checksum(std::span<const uint8_t>(overlappingHeader).subspan(12)));
    DexFileInfo overlapInfo;
    const auto overlapStatus = inspectDex(overlappingHeader, overlapInfo);
    assert(!overlapStatus);
    assert(overlapStatus.code == mosaic::core::StatusCode::InvalidFormat);

    auto v41 = makeMinimalDex("041");
    DexFileInfo v41Info;
    const auto v41Status = inspectDex(v41, v41Info);
    assert(!v41Status);
    assert(v41Status.code == mosaic::core::StatusCode::Unsupported);

    return 0;
}
