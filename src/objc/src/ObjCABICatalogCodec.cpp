/*
 * Mosaic — canonical Objective-C ABI catalog codec.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/objc/ObjCABICatalogCodec.h>

#include <algorithm>
#include <tuple>
#include <utility>

namespace mosaic::objc {
namespace {

constexpr std::string_view kCatalogHeader = "MOSAIC-OBJC-ABI\t1";
constexpr size_t kMaximumCatalogBytes = 4U * 1024U * 1024U;
constexpr size_t kMaximumCatalogRecords = 16'384U;
constexpr size_t kMaximumClassNameBytes = 256U;
constexpr size_t kMaximumSelectorBytes = 1'024U;
constexpr size_t kMaximumEncodingBytes = 4'096U;

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status exhausted(std::string_view message) {
    return core::Status::error(core::StatusCode::ResourceExhausted, message);
}
core::Status validateRecord(const ObjCABIMethodRecord& record) {
    if (record.className.empty() || record.selector.empty() || record.encoding.empty()) {
        return invalid("Objective-C ABI catalog record contains an empty field");
    }
    if (record.className.size() > kMaximumClassNameBytes ||
        record.selector.size() > kMaximumSelectorBytes ||
        record.encoding.size() > kMaximumEncodingBytes) {
        return exhausted("Objective-C ABI catalog record exceeds its field safety limit");
    }
    return core::Status::ok();
}

std::string unescapeField(std::string_view value) {
    std::string result;
    result.reserve(value.size());
    bool escaped = false;
    for (const char character : value) {
        if (!escaped) {
            if (character == '\\')
                escaped = true;
            else
                result.push_back(character);
            continue;
        }
        switch (character) {
        case 't':
            result.push_back('\t');
            break;
        case 'n':
            result.push_back('\n');
            break;
        case 'r':
            result.push_back('\r');
            break;
        case '\\':
            result.push_back('\\');
            break;
        default:
            result.push_back('\\');
            result.push_back(character);
            break;
        }
        escaped = false;
    }
    if (escaped)
        result.push_back('\\');
    return result;
}

void appendEscaped(std::string_view value, std::string& out) {
    for (const char character : value) {
        switch (character) {
        case '\t':
            out.append("\\t");
            break;
        case '\n':
            out.append("\\n");
            break;
        case '\r':
            out.append("\\r");
            break;
        case '\\':
            out.append("\\\\");
            break;
        default:
            out.push_back(character);
            break;
        }
    }
}

bool sameKey(const ObjCABIMethodRecord& left, const ObjCABIMethodRecord& right) {
    return left.classMethod == right.classMethod && left.className == right.className &&
           left.selector == right.selector;
}
core::Status normalizeRecords(std::vector<ObjCABIMethodRecord>& records) {
    std::sort(records.begin(), records.end(), [](const auto& left, const auto& right) {
        return std::tie(left.className, left.selector, left.classMethod, left.encoding) <
               std::tie(right.className, right.selector, right.classMethod, right.encoding);
    });

    std::vector<ObjCABIMethodRecord> normalized;
    normalized.reserve(records.size());
    for (auto& record : records) {
        if (!normalized.empty() && sameKey(normalized.back(), record)) {
            if (normalized.back().encoding != record.encoding) {
                return core::Status::error(
                    core::StatusCode::IntegrityFailure,
                    "Objective-C ABI catalog contains conflicting signatures");
            }
            continue;
        }
        normalized.push_back(std::move(record));
    }
    records = std::move(normalized);
    return core::Status::ok();
}

std::string_view trimCarriageReturn(std::string_view line) {
    if (!line.empty() && line.back() == '\r')
        line.remove_suffix(1);
    return line;
}

} // namespace
core::Status ObjCABICatalogCodec::parse(std::string_view text,
                                        std::vector<ObjCABIMethodRecord>& out,
                                        ObjCABICatalogParseOptions options) {
    if (text.empty())
        return invalid("Objective-C ABI catalog is empty");
    if (text.size() > kMaximumCatalogBytes) {
        return exhausted("Objective-C ABI catalog exceeds the 4 MiB safety limit");
    }

    size_t cursor = 0;
    const size_t firstEnd = text.find('\n');
    const size_t firstLimit = firstEnd == std::string_view::npos ? text.size() : firstEnd;
    const auto firstLine = trimCarriageReturn(text.substr(0, firstLimit));
    if (firstLine == kCatalogHeader) {
        cursor = firstEnd == std::string_view::npos ? text.size() : firstEnd + 1U;
    } else if (!options.allowLegacyHeaderless) {
        return invalid("Objective-C ABI catalog has no supported format header");
    }

    std::vector<ObjCABIMethodRecord> parsed;
    parsed.reserve(256U);
    while (cursor < text.size()) {
        const size_t lineEnd = text.find('\n', cursor);
        const size_t end = lineEnd == std::string_view::npos ? text.size() : lineEnd;
        const auto line = trimCarriageReturn(text.substr(cursor, end - cursor));
        cursor = lineEnd == std::string_view::npos ? text.size() : lineEnd + 1U;
        if (line.empty() || line.front() == '#')
            continue;
        if (parsed.size() >= kMaximumCatalogRecords) {
            return exhausted("Objective-C ABI catalog exceeds its record safety limit");
        }

        const size_t first = line.find('\t');
        const size_t second =
            first == std::string_view::npos ? std::string_view::npos : line.find('\t', first + 1U);
        const size_t third = second == std::string_view::npos ? std::string_view::npos
                                                              : line.find('\t', second + 1U);
        if (first != 1U || second == std::string_view::npos || third == std::string_view::npos ||
            line.find('\t', third + 1U) != std::string_view::npos) {
            return invalid("Objective-C ABI catalog line is malformed");
        }

        const char kind = line.front();
        if (kind != 'I' && kind != 'C') {
            return invalid("Objective-C ABI catalog method kind is invalid");
        }

        ObjCABIMethodRecord record;
        record.classMethod = kind == 'C';
        record.className = unescapeField(line.substr(first + 1U, second - first - 1U));
        record.selector = unescapeField(line.substr(second + 1U, third - second - 1U));
        record.encoding = unescapeField(line.substr(third + 1U));
        auto status = validateRecord(record);
        if (!status)
            return status;
        parsed.push_back(std::move(record));
    }

    auto status = normalizeRecords(parsed);
    if (!status)
        return status;
    out = std::move(parsed);
    return core::Status::ok();
}

core::Status ObjCABICatalogCodec::serialize(std::span<const ObjCABIMethodRecord> records,
                                            std::string& out) {
    if (records.size() > kMaximumCatalogRecords) {
        return exhausted("Objective-C ABI catalog exceeds its record safety limit");
    }

    std::vector<ObjCABIMethodRecord> normalized(records.begin(), records.end());
    for (const auto& record : normalized) {
        auto status = validateRecord(record);
        if (!status)
            return status;
    }
    auto status = normalizeRecords(normalized);
    if (!status)
        return status;

    std::string encoded(kCatalogHeader);
    encoded.push_back('\n');
    for (const auto& record : normalized) {
        encoded.push_back(record.classMethod ? 'C' : 'I');
        encoded.push_back('\t');
        appendEscaped(record.className, encoded);
        encoded.push_back('\t');
        appendEscaped(record.selector, encoded);
        encoded.push_back('\t');
        appendEscaped(record.encoding, encoded);
        encoded.push_back('\n');
        if (encoded.size() > kMaximumCatalogBytes) {
            return exhausted("Objective-C ABI catalog exceeds the 4 MiB safety limit");
        }
    }

    out = std::move(encoded);
    return core::Status::ok();
}

} // namespace mosaic::objc
