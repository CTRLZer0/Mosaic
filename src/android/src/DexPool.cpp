/*
 * Mosaic — DEX constant-pool access implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: resolves validated classic-DEX string_ids/type_ids without exposing
 *         unchecked offsets to the semantic runtime.
 * Changelog:
 * - 2026-08-31: initial bounded string/type pool resolver.
 */
#include <mosaic/android/DexPool.h>

#include <mosaic/android/DexFile.h>

#include <limits>

namespace mosaic::android {
namespace {

constexpr size_t kStringIdsSizeOffset = 56;
constexpr size_t kStringIdsOffsetOffset = 60;
constexpr size_t kTypeIdsSizeOffset = 64;
constexpr size_t kTypeIdsOffsetOffset = 68;
constexpr size_t kDataSizeOffset = 104;
constexpr size_t kDataOffsetOffset = 108;
constexpr size_t kMaximumStringBytes = 1024u * 1024u;

uint32_t read32(const uint8_t* bytes) noexcept {
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8u) |
           (static_cast<uint32_t>(bytes[2]) << 16u) |
           (static_cast<uint32_t>(bytes[3]) << 24u);
}

bool rangeWithin(size_t offset, size_t length, size_t total) noexcept {
    return offset <= total && length <= total - offset;
}

bool readUleb128(std::span<const uint8_t> bytes,
                 size_t& cursor,
                 size_t limit,
                 uint32_t& value) noexcept {
    uint32_t result = 0;
    for (uint32_t index = 0; index < 5; ++index) {
        if (cursor >= limit || cursor >= bytes.size()) return false;
        const uint8_t byte = bytes[cursor++];
        if (index == 4 && (byte & 0xf0u) != 0) return false;
        result |= static_cast<uint32_t>(byte & 0x7fu) << (index * 7u);
        if ((byte & 0x80u) == 0) {
            value = result;
            return true;
        }
    }
    return false;
}

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status resolveValidatedString(std::span<const uint8_t> dex,
                                    uint32_t stringIndex,
                                    std::string& out) {
    out.clear();
    const uint32_t stringCount = read32(dex.data() + kStringIdsSizeOffset);
    const uint32_t stringIdsOffset = read32(dex.data() + kStringIdsOffsetOffset);
    if (stringIndex >= stringCount) return invalid("DEX string index exceeds string_ids");

    const uint64_t idOffset64 = static_cast<uint64_t>(stringIdsOffset) +
                                static_cast<uint64_t>(stringIndex) * 4u;
    if (idOffset64 > std::numeric_limits<size_t>::max() ||
        !rangeWithin(static_cast<size_t>(idOffset64), 4, dex.size())) {
        return invalid("DEX string_id exceeds file bounds");
    }
    const uint32_t stringDataOffset = read32(dex.data() + static_cast<size_t>(idOffset64));

    const uint32_t dataOffset = read32(dex.data() + kDataOffsetOffset);
    const uint32_t dataSize = read32(dex.data() + kDataSizeOffset);
    const uint64_t dataEnd64 = static_cast<uint64_t>(dataOffset) + dataSize;
    if (dataOffset == 0 || dataSize == 0 || dataEnd64 > dex.size() ||
        stringDataOffset < dataOffset || stringDataOffset >= dataEnd64) {
        return invalid("DEX string_data is outside the data section");
    }
    const size_t dataEnd = static_cast<size_t>(dataEnd64);

    size_t cursor = stringDataOffset;
    uint32_t utf16Length = 0;
    if (!readUleb128(dex, cursor, dataEnd, utf16Length)) {
        return invalid("DEX string_data has malformed UTF-16 length");
    }
    (void)utf16Length;

    const size_t begin = cursor;
    while (cursor < dataEnd && dex[cursor] != 0) {
        if (cursor - begin >= kMaximumStringBytes) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "DEX string exceeds runtime limit");
        }
        ++cursor;
    }
    if (cursor >= dataEnd) return invalid("DEX string_data is not NUL terminated");

    // DEX stores MUTF-8. Preserve encoded bytes here; the Android string layer
    // owns full MUTF-8/UTF-16 normalization. ASCII/ordinary UTF-8 survives 1:1.
    out.assign(reinterpret_cast<const char*>(dex.data() + begin), cursor - begin);
    return core::Status::ok();
}

}  // namespace

core::Status resolveDexString(std::span<const uint8_t> dex,
                              uint32_t stringIndex,
                              std::string& out) {
    DexFileInfo info;
    auto status = inspectDex(dex, info);
    if (!status) return status;
    return resolveValidatedString(dex, stringIndex, out);
}

core::Status resolveDexTypeDescriptor(std::span<const uint8_t> dex,
                                      uint32_t typeIndex,
                                      std::string& out) {
    out.clear();
    DexFileInfo info;
    auto status = inspectDex(dex, info);
    if (!status) return status;

    const uint32_t typeCount = read32(dex.data() + kTypeIdsSizeOffset);
    const uint32_t typeIdsOffset = read32(dex.data() + kTypeIdsOffsetOffset);
    if (typeIndex >= typeCount) return invalid("DEX type index exceeds type_ids");

    const uint64_t idOffset64 = static_cast<uint64_t>(typeIdsOffset) +
                                static_cast<uint64_t>(typeIndex) * 4u;
    if (idOffset64 > std::numeric_limits<size_t>::max() ||
        !rangeWithin(static_cast<size_t>(idOffset64), 4, dex.size())) {
        return invalid("DEX type_id exceeds file bounds");
    }
    const uint32_t descriptorIndex = read32(dex.data() + static_cast<size_t>(idOffset64));
    status = resolveValidatedString(dex, descriptorIndex, out);
    if (!status) return status;
    if (out.empty()) return invalid("DEX type descriptor is empty");
    return core::Status::ok();
}

}  // namespace mosaic::android
