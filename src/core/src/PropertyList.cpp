/*
 * Mosaic — bounded binary property-list parser.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/core/PropertyList.h>

#include <bit>
#include <cstring>
#include <limits>
#include <optional>

namespace mosaic::core {
namespace {

[[nodiscard]] Status plistError(std::string message) {
    return Status::error(StatusCode::InvalidFormat, std::move(message));
}

[[nodiscard]] bool rangeFits(std::size_t offset, std::uint64_t length,
                             std::size_t size) noexcept {
    return offset <= size && length <= static_cast<std::uint64_t>(size - offset);
}

[[nodiscard]] bool multiplyFits(std::uint64_t left, std::uint64_t right,
                                std::uint64_t& result) noexcept {
    if (left != 0 && right > std::numeric_limits<std::uint64_t>::max() / left) return false;
    result = left * right;
    return true;
}

[[nodiscard]] bool loadUnsigned(std::span<const std::uint8_t> bytes,
                                std::size_t offset, std::size_t width,
                                std::uint64_t& value) noexcept {
    if (width == 0 || width > 8 || !rangeFits(offset, width, bytes.size())) return false;
    value = 0;
    for (std::size_t index = 0; index < width; ++index)
        value = (value << 8u) | bytes[offset + index];
    return true;
}

void appendUtf8(std::uint32_t scalar, std::string& output) {
    if (scalar <= 0x7fu) output.push_back(static_cast<char>(scalar));
    else if (scalar <= 0x7ffu) {
        output.push_back(static_cast<char>(0xc0u | (scalar >> 6u)));
        output.push_back(static_cast<char>(0x80u | (scalar & 0x3fu)));
    } else if (scalar <= 0xffffu) {
        output.push_back(static_cast<char>(0xe0u | (scalar >> 12u)));
        output.push_back(static_cast<char>(0x80u | ((scalar >> 6u) & 0x3fu)));
        output.push_back(static_cast<char>(0x80u | (scalar & 0x3fu)));
    } else {
        output.push_back(static_cast<char>(0xf0u | (scalar >> 18u)));
        output.push_back(static_cast<char>(0x80u | ((scalar >> 12u) & 0x3fu)));
        output.push_back(static_cast<char>(0x80u | ((scalar >> 6u) & 0x3fu)));
        output.push_back(static_cast<char>(0x80u | (scalar & 0x3fu)));
    }
}

[[nodiscard]] bool utf16beToUtf8(std::span<const std::uint8_t> bytes,
                                 std::string& output) {
    if ((bytes.size() & 1u) != 0) return false;
    output.clear();
    output.reserve(bytes.size());
    for (std::size_t offset = 0; offset < bytes.size(); offset += 2) {
        std::uint32_t unit = (static_cast<std::uint32_t>(bytes[offset]) << 8u) |
                             bytes[offset + 1];
        if (unit >= 0xd800u && unit <= 0xdbffu) {
            if (offset + 3 >= bytes.size()) return false;
            const std::uint32_t low =
                (static_cast<std::uint32_t>(bytes[offset + 2]) << 8u) |
                bytes[offset + 3];
            if (low < 0xdc00u || low > 0xdfffu) return false;
            const std::uint32_t scalar = 0x10000u +
                ((unit - 0xd800u) << 10u) + (low - 0xdc00u);
            appendUtf8(scalar, output);
            offset += 2;
        } else if (unit >= 0xdc00u && unit <= 0xdfffu) {
            return false;
        } else {
            appendUtf8(unit, output);
        }
    }
    return true;
}

class BinaryPropertyListParser {
public:
    BinaryPropertyListParser(std::span<const std::uint8_t> bytes,
                             PropertyListParseOptions options)
        : bytes_(bytes), options_(options) {}

    [[nodiscard]] Status parse(PropertyListValue& output);

private:
    [[nodiscard]] Status parseObject(std::uint64_t reference,
                                     std::uint32_t depth,
                                     PropertyListValue& output);
    [[nodiscard]] Status parseLength(std::size_t markerOffset,
                                     std::uint8_t info,
                                     std::uint64_t& length,
                                     std::size_t& payloadOffset) const;
    [[nodiscard]] bool readReference(std::size_t offset,
                                     std::uint64_t& reference) const;

    std::span<const std::uint8_t> bytes_;
    PropertyListParseOptions options_;
    std::size_t offsetIntegerSize_ = 0;
    std::size_t objectReferenceSize_ = 0;
    std::uint64_t objectCount_ = 0;
    std::uint64_t topObject_ = 0;
    std::uint64_t offsetTableOffset_ = 0;
    std::vector<std::uint64_t> objectOffsets_;
    std::vector<std::uint8_t> states_;
    std::vector<std::optional<PropertyListValue>> cache_;
};

Status BinaryPropertyListParser::parse(PropertyListValue& output) {
    if (bytes_.size() < 8 + 32 ||
        std::string_view(reinterpret_cast<const char*>(bytes_.data()), 8) != "bplist00")
        return plistError("not a binary property list");

    const auto trailer = bytes_.size() - 32;
    offsetIntegerSize_ = bytes_[trailer + 6];
    objectReferenceSize_ = bytes_[trailer + 7];
    if (offsetIntegerSize_ == 0 || offsetIntegerSize_ > 8 ||
        objectReferenceSize_ == 0 || objectReferenceSize_ > 8)
        return plistError("binary property-list trailer has invalid integer widths");

    if (!loadUnsigned(bytes_, trailer + 8, 8, objectCount_) ||
        !loadUnsigned(bytes_, trailer + 16, 8, topObject_) ||
        !loadUnsigned(bytes_, trailer + 24, 8, offsetTableOffset_))
        return plistError("binary property-list trailer is truncated");

    if (objectCount_ == 0 || objectCount_ > options_.maxObjects ||
        topObject_ >= objectCount_ || offsetTableOffset_ < 8 ||
        offsetTableOffset_ >= trailer)
        return plistError("binary property-list trailer values are out of bounds");

    std::uint64_t tableBytes = 0;
    if (!multiplyFits(objectCount_, offsetIntegerSize_, tableBytes) ||
        !rangeFits(static_cast<std::size_t>(offsetTableOffset_), tableBytes, trailer))
        return plistError("binary property-list offset table exceeds source bounds");

    objectOffsets_.resize(static_cast<std::size_t>(objectCount_));
    for (std::uint64_t index = 0; index < objectCount_; ++index) {
        std::uint64_t offset = 0;
        const auto entry = static_cast<std::size_t>(offsetTableOffset_ +
            index * offsetIntegerSize_);
        if (!loadUnsigned(bytes_, entry, offsetIntegerSize_, offset) ||
            offset < 8 || offset >= offsetTableOffset_)
            return plistError("binary property-list object offset is invalid");
        objectOffsets_[static_cast<std::size_t>(index)] = offset;
    }
    states_.assign(static_cast<std::size_t>(objectCount_), 0);
    cache_.resize(static_cast<std::size_t>(objectCount_));
    return parseObject(topObject_, 0, output);
}

bool BinaryPropertyListParser::readReference(std::size_t offset,
                                             std::uint64_t& reference) const {
    return loadUnsigned(bytes_, offset, objectReferenceSize_, reference) &&
           reference < objectCount_;
}

Status BinaryPropertyListParser::parseLength(std::size_t markerOffset,
                                             std::uint8_t info,
                                             std::uint64_t& length,
                                             std::size_t& payloadOffset) const {
    payloadOffset = markerOffset + 1;
    if (info != 0x0fu) {
        length = info;
        return Status::ok();
    }
    if (payloadOffset >= bytes_.size())
        return plistError("binary property-list extended length is truncated");
    const auto marker = bytes_[payloadOffset];
    if ((marker >> 4u) != 0x1u)
        return plistError("binary property-list extended length is not an integer");
    const auto exponent = marker & 0x0fu;
    if (exponent > 3)
        return plistError("binary property-list extended length is too wide");
    const std::size_t width = std::size_t{1} << exponent;
    if (!loadUnsigned(bytes_, payloadOffset + 1, width, length))
        return plistError("binary property-list extended length is truncated");
    payloadOffset += 1 + width;
    return Status::ok();
}

Status BinaryPropertyListParser::parseObject(std::uint64_t reference,
                                             std::uint32_t depth,
                                             PropertyListValue& output) {
    if (reference >= objectCount_) return plistError("binary property-list reference out of range");
    if (depth > options_.maxDepth) return plistError("binary property-list nesting exceeds limit");
    const auto index = static_cast<std::size_t>(reference);
    if (states_[index] == 2) { output = *cache_[index]; return Status::ok(); }
    if (states_[index] == 1) return plistError("binary property-list object graph contains a cycle");
    states_[index] = 1;

    const auto markerOffset = static_cast<std::size_t>(objectOffsets_[index]);
    if (markerOffset >= bytes_.size()) return plistError("binary property-list object is truncated");
    const auto marker = bytes_[markerOffset];
    const auto type = marker >> 4u;
    const auto info = marker & 0x0fu;
    PropertyListValue parsed;

    if (type == 0x0u) {
        if (marker == 0x08u) parsed.storage = false;
        else if (marker == 0x09u) parsed.storage = true;
        else if (marker == 0x00u || marker == 0x0fu) parsed.storage = std::monostate{};
        else return plistError("unsupported binary property-list simple object");
    } else if (type == 0x1u) {
        if (info > 3) return plistError("binary property-list integer is wider than 64 bits");
        const std::size_t width = std::size_t{1} << info;
        std::uint64_t raw = 0;
        if (!loadUnsigned(bytes_, markerOffset + 1, width, raw))
            return plistError("binary property-list integer is truncated");
        if (width < 8) {
            const auto bits = static_cast<unsigned>(width * 8);
            if ((raw & (std::uint64_t{1} << (bits - 1u))) != 0)
                raw |= (~std::uint64_t{0}) << bits;
        }
        parsed.storage = std::bit_cast<std::int64_t>(raw);
    } else if (type == 0x2u) {
        const std::size_t width = std::size_t{1} << info;
        std::uint64_t raw = 0;
        if ((width != 4 && width != 8) ||
            !loadUnsigned(bytes_, markerOffset + 1, width, raw))
            return plistError("binary property-list real has invalid width");
        if (width == 4) {
            const auto bits = static_cast<std::uint32_t>(raw);
            parsed.storage = static_cast<double>(std::bit_cast<float>(bits));
        } else parsed.storage = std::bit_cast<double>(raw);

    } else if (type == 0x3u) {
        if (info != 0x3u) return plistError("binary property-list date marker is invalid");
        std::uint64_t raw = 0;
        if (!loadUnsigned(bytes_, markerOffset + 1, 8, raw))
            return plistError("binary property-list date is truncated");
        parsed.storage = PropertyListDate{std::bit_cast<double>(raw)};
    } else if (type == 0x4u || type == 0x5u || type == 0x6u || type == 0x7u) {
        std::uint64_t length = 0;
        std::size_t payloadOffset = 0;
        auto status = parseLength(markerOffset, info, length, payloadOffset);
        if (!status) return status;
        std::uint64_t byteLength = length;
        if (type == 0x6u) {
            if (!multiplyFits(length, 2, byteLength))
                return plistError("binary property-list UTF-16 length overflows");
        }
        if (byteLength > options_.maxDataBytes ||
            !rangeFits(payloadOffset, byteLength, bytes_.size()))
            return plistError("binary property-list scalar payload exceeds bounds");
        const auto payload = bytes_.subspan(payloadOffset, static_cast<std::size_t>(byteLength));
        if (type == 0x4u) {
            parsed.storage = PropertyListValue::Data(payload.begin(), payload.end());
        } else if (type == 0x6u) {
            std::string text;
            if (!utf16beToUtf8(payload, text))
                return plistError("binary property-list UTF-16 string is invalid");
            parsed.storage = std::move(text);
        } else {
            parsed.storage = std::string(reinterpret_cast<const char*>(payload.data()), payload.size());
        }

    } else if (type == 0x8u) {
        const std::size_t width = static_cast<std::size_t>(info) + 1u;
        std::uint64_t value = 0;
        if (width > 8 || !loadUnsigned(bytes_, markerOffset + 1, width, value))
            return plistError("binary property-list UID has invalid width");
        parsed.storage = PropertyListUid{value};
    } else if (type == 0xau || type == 0xbu || type == 0xcu) {
        std::uint64_t length = 0;
        std::size_t payloadOffset = 0;
        auto status = parseLength(markerOffset, info, length, payloadOffset);
        if (!status) return status;
        if (length > options_.maxContainerEntries)
            return plistError("binary property-list array exceeds entry limit");
        std::uint64_t referenceBytes = 0;
        if (!multiplyFits(length, objectReferenceSize_, referenceBytes) ||
            !rangeFits(payloadOffset, referenceBytes, bytes_.size()))
            return plistError("binary property-list array references exceed bounds");
        PropertyListValue::Array array;
        array.reserve(static_cast<std::size_t>(length));
        for (std::uint64_t item = 0; item < length; ++item) {
            std::uint64_t childReference = 0;
            const auto refOffset = payloadOffset + static_cast<std::size_t>(item * objectReferenceSize_);
            if (!readReference(refOffset, childReference))
                return plistError("binary property-list array reference is invalid");
            PropertyListValue child;
            status = parseObject(childReference, depth + 1, child);
            if (!status) return status;
            array.push_back(std::move(child));
        }
        parsed.storage = std::move(array);

    } else if (type == 0xdu) {
        std::uint64_t length = 0;
        std::size_t payloadOffset = 0;
        auto status = parseLength(markerOffset, info, length, payloadOffset);
        if (!status) return status;
        if (length > options_.maxContainerEntries)
            return plistError("binary property-list dictionary exceeds entry limit");
        std::uint64_t oneSideBytes = 0;
        if (!multiplyFits(length, objectReferenceSize_, oneSideBytes) ||
            oneSideBytes > std::numeric_limits<std::uint64_t>::max() / 2 ||
            !rangeFits(payloadOffset, oneSideBytes * 2, bytes_.size()))
            return plistError("binary property-list dictionary references exceed bounds");
        PropertyListValue::Dictionary dictionary;
        for (std::uint64_t item = 0; item < length; ++item) {
            std::uint64_t keyReference = 0;
            std::uint64_t valueReference = 0;
            const auto keyOffset = payloadOffset + static_cast<std::size_t>(item * objectReferenceSize_);
            const auto valueOffset = payloadOffset + static_cast<std::size_t>(oneSideBytes +
                item * objectReferenceSize_);
            if (!readReference(keyOffset, keyReference) || !readReference(valueOffset, valueReference))
                return plistError("binary property-list dictionary reference is invalid");
            PropertyListValue key;
            PropertyListValue value;
            status = parseObject(keyReference, depth + 1, key);
            if (!status) return status;
            const auto* keyString = key.string();
            if (!keyString) return plistError("binary property-list dictionary key is not a string");
            status = parseObject(valueReference, depth + 1, value);
            if (!status) return status;
            dictionary[*keyString] = std::move(value);
        }
        parsed.storage = std::move(dictionary);
    } else {
        return plistError("unsupported binary property-list object type");
    }

    cache_[index] = parsed;
    states_[index] = 2;
    output = std::move(parsed);
    return Status::ok();
}

} // namespace

Status parseBinaryPropertyList(std::span<const std::uint8_t> bytes,
                               PropertyListValue& output,
                               const PropertyListParseOptions& options) {
    BinaryPropertyListParser parser(bytes, options);
    return parser.parse(output);
}

const PropertyListValue* propertyListValue(
    const PropertyListValue::Dictionary& dictionary,
    std::string_view key) noexcept {
    const auto found = dictionary.find(key);
    return found == dictionary.end() ? nullptr : &found->second;
}

std::string propertyListString(
    const PropertyListValue::Dictionary& dictionary,
    std::string_view key) {
    const auto* value = propertyListValue(dictionary, key);
    if (!value) return {};
    const auto* text = value->string();
    return text ? *text : std::string{};
}

} // namespace mosaic::core
