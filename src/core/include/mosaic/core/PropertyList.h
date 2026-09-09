/*
 * Mosaic — portable Apple property-list representation and parser.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::core {

struct PropertyListUid { std::uint64_t value = 0; };
struct PropertyListDate { double secondsSince2001 = 0.0; };

struct PropertyListValue {
    using Data = std::vector<std::uint8_t>;
    using Array = std::vector<PropertyListValue>;
    using Dictionary = std::map<std::string, PropertyListValue, std::less<>>;

    using Storage = std::variant<std::monostate, bool, std::int64_t, double,
                                 std::string, Data, Array, Dictionary,
                                 PropertyListUid, PropertyListDate>;

    Storage storage;

    [[nodiscard]] const std::string* string() const noexcept {
        return std::get_if<std::string>(&storage);
    }
    [[nodiscard]] const Dictionary* dictionary() const noexcept {
        return std::get_if<Dictionary>(&storage);
    }
    [[nodiscard]] const Array* array() const noexcept {
        return std::get_if<Array>(&storage);
    }
};

struct PropertyListParseOptions {
    std::uint64_t maxObjects = 1'000'000;
    std::uint64_t maxContainerEntries = 1'000'000;
    std::uint64_t maxDataBytes = 256ull * 1024ull * 1024ull;
    std::uint32_t maxDepth = 128;
};

[[nodiscard]] Status parseBinaryPropertyList(
    std::span<const std::uint8_t> bytes,
    PropertyListValue& output,
    const PropertyListParseOptions& options = {});

[[nodiscard]] const PropertyListValue* propertyListValue(
    const PropertyListValue::Dictionary& dictionary,
    std::string_view key) noexcept;

[[nodiscard]] std::string propertyListString(
    const PropertyListValue::Dictionary& dictionary,
    std::string_view key);

} // namespace mosaic::core
