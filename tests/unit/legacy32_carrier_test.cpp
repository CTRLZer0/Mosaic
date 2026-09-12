/*
 * Mosaic — Legacy32 signed-carrier contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32Carrier.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

using namespace mosaic::legacy32;

namespace {

uint32_t le32(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint32_t>(bytes[offset]) |
           (static_cast<uint32_t>(bytes[offset + 1U]) << 8U) |
           (static_cast<uint32_t>(bytes[offset + 2U]) << 16U) |
           (static_cast<uint32_t>(bytes[offset + 3U]) << 24U);
}

uint64_t le64(std::span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint64_t>(le32(bytes, offset)) |
           (static_cast<uint64_t>(le32(bytes, offset + 4U)) << 32U);
}

bool fixedEquals(std::span<const uint8_t> bytes, size_t offset,
                 const char* value) {
    const size_t count = std::strlen(value);
    return count <= 16U && std::memcmp(bytes.data() + offset, value, count) == 0;
}

}  // namespace

int main() {
    std::vector<uint8_t> code(64U);
    for (size_t index = 0U; index < code.size(); ++index) {
        code[index] = static_cast<uint8_t>(index ^ 0xA5U);
    }

    std::vector<uint8_t> carrier;
    AOT32CarrierLayout layout;
    assert(AOT32Carrier::build(code, carrier, &layout));
    assert(layout.codeFileOffset == AOT32Carrier::kCodeAlignment);
    assert(layout.codeSize == code.size());
    assert(layout.linkeditFileOffset == 0x8000U);
    assert(carrier.size() == layout.linkeditFileOffset);
    assert((carrier.size() % AOT32Carrier::kCodeAlignment) == 0U);

    const auto bytes = std::span<const uint8_t>(carrier);
    assert(le32(bytes, 0U) == 0xfeedfacfU);      // MH_MAGIC_64
    assert(le32(bytes, 4U) == 0x0100000cU);     // CPU_TYPE_ARM64
    assert(le32(bytes, 12U) == 6U);             // MH_DYLIB
    assert(le32(bytes, 16U) == 6U);             // ncmds

    size_t cursor = 32U;
    assert(le32(bytes, cursor) == 0x19U);        // LC_SEGMENT_64 __TEXT
    assert(fixedEquals(bytes, cursor + 8U, "__TEXT"));
    assert(le64(bytes, cursor + 40U) == 0U);     // fileoff
    assert(le64(bytes, cursor + 48U) == layout.linkeditFileOffset);
    assert(le32(bytes, cursor + 64U) == 1U);     // one section

    const size_t section = cursor + 72U;
    assert(fixedEquals(bytes, section + 0U, "__mo32"));
    assert(fixedEquals(bytes, section + 16U, "__TEXT"));
    assert(le64(bytes, section + 32U) == layout.codeFileOffset);
    assert(le64(bytes, section + 40U) == code.size());
    assert(le32(bytes, section + 48U) == layout.codeFileOffset);

    cursor += 72U + 80U;
    assert(le32(bytes, cursor) == 0x19U);        // LC_SEGMENT_64 __LINKEDIT
    assert(fixedEquals(bytes, cursor + 8U, "__LINKEDIT"));
    assert(le64(bytes, cursor + 40U) == layout.linkeditFileOffset);

    // Walk remaining commands and ensure an LC_CODE_SIGNATURE slot exists.
    const uint32_t commandCount = le32(bytes, 16U);
    cursor = 32U;
    bool sawCodeSignature = false;
    for (uint32_t index = 0U; index < commandCount; ++index) {
        const uint32_t command = le32(bytes, cursor);
        const uint32_t size = le32(bytes, cursor + 4U);
        assert(size >= 8U);
        if (command == 0x1dU) {
            sawCodeSignature = true;
            assert(le32(bytes, cursor + 8U) == 0U);
            assert(le32(bytes, cursor + 12U) == 0U);
        }
        cursor += size;
    }
    assert(sawCodeSignature);

    assert(std::equal(code.begin(), code.end(),
                      carrier.begin() + layout.codeFileOffset));

    std::vector<uint8_t> emptyCarrier;
    assert(!AOT32Carrier::build({}, emptyCarrier));
    return 0;
}
