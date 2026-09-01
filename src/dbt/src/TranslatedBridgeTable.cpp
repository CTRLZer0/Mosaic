/*
 * Mosaic — immutable translated runtime bridge table.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslatedBridgeTable.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <set>
#include <type_traits>

namespace mosaic::dbt {
namespace {

constexpr uint32_t kBridgeMagic = 0x52424f4dU;  // "MOBR" little-endian
constexpr uint32_t kBridgeVersion = 1U;
constexpr size_t kMaximumBridgeCount = 1'000'000U;
constexpr size_t kMaximumBridgeTableBytes = 64U * 1024U * 1024U;

struct DiskHeader {
    uint32_t magic = kBridgeMagic;
    uint32_t version = kBridgeVersion;
    uint64_t recordCount = 0;
    uint64_t recordsOffset = 0;
    uint64_t stringsOffset = 0;
    uint64_t stringsSize = 0;
};

struct DiskRecord {
    uint64_t guestPC = 0;
    uint64_t installNameOffset = 0;
    uint64_t symbolNameOffset = 0;
    uint32_t installNameSize = 0;
    uint32_t symbolNameSize = 0;
    uint32_t importerIndex = 0;
    uint8_t kind = 0;
    std::array<uint8_t, 3> reserved{};
};

static_assert(std::endian::native == std::endian::little,
              "Mosaic translated bridge tables require a little-endian host");
static_assert(std::is_standard_layout_v<DiskHeader> && sizeof(DiskHeader) == 40);
static_assert(std::is_standard_layout_v<DiskRecord> && sizeof(DiskRecord) == 40);

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool addOverflows(uint64_t left, uint64_t right) {
    return right > std::numeric_limits<uint64_t>::max() - left;
}

bool multiplyOverflows(uint64_t left, uint64_t right) {
    return left != 0 && right > std::numeric_limits<uint64_t>::max() / left;
}

bool rangeFits(uint64_t offset, uint64_t size, uint64_t limit) {
    return offset <= limit && size <= limit - offset;
}

core::Status appendString(const std::string& value,
                          std::vector<uint8_t>& strings,
                          uint64_t& offset,
                          uint32_t& size) {
    if (value.empty() || value.size() > std::numeric_limits<uint32_t>::max()) {
        return invalid("translated bridge string is empty or too large");
    }
    if (strings.size() > std::numeric_limits<uint64_t>::max() - value.size()) {
        return invalid("translated bridge string table overflows");
    }
    offset = strings.size();
    size = static_cast<uint32_t>(value.size());
    strings.insert(strings.end(), value.begin(), value.end());
    return core::Status::ok();
}

core::Status readString(std::span<const uint8_t> strings,
                        uint64_t offset,
                        uint32_t size,
                        std::string& out) {
    if (size == 0 || !rangeFits(offset, size, strings.size())) {
        return invalid("translated bridge string range is invalid");
    }
    out.assign(reinterpret_cast<const char*>(strings.data() + offset), size);
    return core::Status::ok();
}

}  // namespace

core::Status validateTranslatedBridgeTable(
    const TranslatedBridgeTableData& table) {
    if (table.records.size() > kMaximumBridgeCount) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "translated bridge table exceeds safety limit");
    }
    std::set<uint64_t> guestPCs;
    for (const auto& record : table.records) {
        if (record.kind != TranslatedBridgeKind::FunctionImport ||
            record.guestPC == 0 || record.installName.empty() ||
            record.symbolName.empty() || !guestPCs.insert(record.guestPC).second) {
            return invalid("translated bridge record is invalid");
        }
    }
    return core::Status::ok();
}

core::Status TranslatedBridgeTable::serialize(
    const TranslatedBridgeTableData& table,
    std::vector<uint8_t>& bytes) const {
    bytes.clear();
    auto status = validateTranslatedBridgeTable(table);
    if (!status) return status;

    DiskHeader header;
    header.recordCount = table.records.size();
    header.recordsOffset = sizeof(DiskHeader);
    if (multiplyOverflows(header.recordCount, sizeof(DiskRecord))) {
        return invalid("translated bridge record table overflows");
    }
    header.stringsOffset = header.recordsOffset +
                           header.recordCount * sizeof(DiskRecord);

    std::vector<DiskRecord> records(table.records.size());
    std::vector<uint8_t> strings;
    for (size_t index = 0; index < table.records.size(); ++index) {
        const auto& source = table.records[index];
        auto& disk = records[index];
        disk.guestPC = source.guestPC;
        disk.importerIndex = source.importerIndex;
        disk.kind = static_cast<uint8_t>(source.kind);
        status = appendString(source.installName, strings,
                              disk.installNameOffset, disk.installNameSize);
        if (!status) return status;
        status = appendString(source.symbolName, strings,
                              disk.symbolNameOffset, disk.symbolNameSize);
        if (!status) return status;
    }
    header.stringsSize = strings.size();
    if (addOverflows(header.stringsOffset, header.stringsSize) ||
        header.stringsOffset + header.stringsSize > kMaximumBridgeTableBytes ||
        header.stringsOffset + header.stringsSize >
            static_cast<uint64_t>(std::numeric_limits<size_t>::max())) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "translated bridge table exceeds byte safety limit");
    }

    bytes.resize(static_cast<size_t>(header.stringsOffset + header.stringsSize));
    std::memcpy(bytes.data(), &header, sizeof(header));
    if (!records.empty()) {
        std::memcpy(bytes.data() + header.recordsOffset, records.data(),
                    records.size() * sizeof(DiskRecord));
    }
    if (!strings.empty()) {
        std::memcpy(bytes.data() + header.stringsOffset, strings.data(), strings.size());
    }
    return core::Status::ok();
}

core::Status TranslatedBridgeTable::parse(
    std::span<const uint8_t> bytes,
    TranslatedBridgeTableData& table) const {
    table = {};
    if (bytes.empty()) return core::Status::ok();
    if (bytes.size() < sizeof(DiskHeader) ||
        bytes.size() > kMaximumBridgeTableBytes) {
        return invalid("translated bridge table size is invalid");
    }

    DiskHeader header;
    std::memcpy(&header, bytes.data(), sizeof(header));
    if (header.magic != kBridgeMagic || header.version != kBridgeVersion ||
        header.recordCount > kMaximumBridgeCount ||
        multiplyOverflows(header.recordCount, sizeof(DiskRecord))) {
        return invalid("translated bridge table header is invalid");
    }
    const uint64_t recordBytes = header.recordCount * sizeof(DiskRecord);
    if (header.recordsOffset != sizeof(DiskHeader) ||
        header.stringsOffset != header.recordsOffset + recordBytes ||
        !rangeFits(header.recordsOffset, recordBytes, bytes.size()) ||
        !rangeFits(header.stringsOffset, header.stringsSize, bytes.size()) ||
        header.stringsOffset + header.stringsSize != bytes.size()) {
        return invalid("translated bridge table layout is invalid");
    }

    const auto strings = bytes.subspan(static_cast<size_t>(header.stringsOffset),
                                       static_cast<size_t>(header.stringsSize));
    table.records.reserve(static_cast<size_t>(header.recordCount));
    for (uint64_t index = 0; index < header.recordCount; ++index) {
        DiskRecord disk;
        const size_t offset = static_cast<size_t>(
            header.recordsOffset + index * sizeof(DiskRecord));
        std::memcpy(&disk, bytes.data() + offset, sizeof(disk));
        if (disk.kind != static_cast<uint8_t>(TranslatedBridgeKind::FunctionImport)) {
            return invalid("translated bridge kind is unsupported");
        }
        TranslatedBridgeRecord record;
        record.kind = static_cast<TranslatedBridgeKind>(disk.kind);
        record.importerIndex = disk.importerIndex;
        record.guestPC = disk.guestPC;
        auto status = readString(strings, disk.installNameOffset,
                                 disk.installNameSize, record.installName);
        if (!status) return status;
        status = readString(strings, disk.symbolNameOffset,
                            disk.symbolNameSize, record.symbolName);
        if (!status) return status;
        table.records.push_back(std::move(record));
    }
    return validateTranslatedBridgeTable(table);
}

}  // namespace mosaic::dbt
