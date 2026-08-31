/*
 * Mosaic — experimental Android binary manifest inspection.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bounded parser for compiled Android binary XML string pools and XML
 *         element attributes used to discover package and launch metadata.
 * Changelog:
 * - 2026-08-31: initial binary AndroidManifest.xml parser.
 */
#include <mosaic/android/AndroidManifest.h>
#include <mosaic/android/ApkPackage.h>

#include <algorithm>
#include <charconv>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

namespace mosaic::android {
namespace {

constexpr uint16_t kResStringPoolType = 0x0001;
constexpr uint16_t kResXmlType = 0x0003;
constexpr uint16_t kXmlStartElementType = 0x0102;
constexpr uint16_t kXmlEndElementType = 0x0103;
constexpr uint32_t kNoIndex = 0xffffffffu;
constexpr uint32_t kUtf8Flag = 0x00000100u;
constexpr uint8_t kTypeReference = 0x01;
constexpr uint8_t kTypeString = 0x03;
constexpr uint8_t kTypeIntDec = 0x10;
constexpr uint8_t kTypeIntHex = 0x11;
constexpr uint8_t kTypeIntBoolean = 0x12;
constexpr size_t kMaxManifestBytes = 8u * 1024u * 1024u;
constexpr uint32_t kMaxStringCount = 262144u;
constexpr uint16_t kMinAttributeSize = 20u;

uint16_t read16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) |
           (static_cast<uint16_t>(p[1]) << 8u);
}

uint32_t read32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8u) |
           (static_cast<uint32_t>(p[2]) << 16u) |
           (static_cast<uint32_t>(p[3]) << 24u);
}

bool rangeWithin(size_t offset, size_t length, size_t total) {
    return offset <= total && length <= total - offset;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7f) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7ff) {
        out.push_back(static_cast<char>(0xc0u | (cp >> 6u)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
    } else if (cp <= 0xffff) {
        out.push_back(static_cast<char>(0xe0u | (cp >> 12u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
    } else {
        out.push_back(static_cast<char>(0xf0u | (cp >> 18u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
    }
}

std::optional<std::pair<uint32_t, size_t>> decodeUtf8Length(std::span<const uint8_t> bytes,
                                                             size_t offset) {
    if (!rangeWithin(offset, 1, bytes.size())) return std::nullopt;
    const uint8_t first = bytes[offset];
    if ((first & 0x80u) == 0) return std::pair<uint32_t, size_t>{first, 1};
    if (!rangeWithin(offset, 2, bytes.size())) return std::nullopt;
    return std::pair<uint32_t, size_t>{
        (static_cast<uint32_t>(first & 0x7fu) << 8u) | bytes[offset + 1], 2};
}

std::optional<std::pair<uint32_t, size_t>> decodeUtf16Length(std::span<const uint8_t> bytes,
                                                              size_t offset) {
    if (!rangeWithin(offset, 2, bytes.size())) return std::nullopt;
    const uint16_t first = read16(bytes.data() + offset);
    if ((first & 0x8000u) == 0) return std::pair<uint32_t, size_t>{first, 2};
    if (!rangeWithin(offset, 4, bytes.size())) return std::nullopt;
    const uint16_t second = read16(bytes.data() + offset + 2);
    return std::pair<uint32_t, size_t>{
        (static_cast<uint32_t>(first & 0x7fffu) << 16u) | second, 4};
}

class StringPool {
public:
    core::Status parse(std::span<const uint8_t> document, size_t chunkOffset,
                       uint16_t headerSize, uint32_t chunkSize) {
        if (headerSize < 28 || !rangeWithin(chunkOffset, chunkSize, document.size()) ||
            chunkSize < headerSize) {
            return core::Status::error(core::StatusCode::InvalidFormat, "Android string pool header is invalid");
        }
        const uint8_t* chunk = document.data() + chunkOffset;
        const uint32_t stringCount = read32(chunk + 8);
        const uint32_t styleCount = read32(chunk + 12);
        flags_ = read32(chunk + 16);
        const uint32_t stringsStart = read32(chunk + 20);
        const uint32_t stylesStart = read32(chunk + 24);
        if (stringCount > kMaxStringCount) {
            return core::Status::error(core::StatusCode::Unsupported, "Android manifest string pool exceeds limit");
        }
        const uint64_t offsetBytes = static_cast<uint64_t>(stringCount + styleCount) * 4ull;
        if (offsetBytes > std::numeric_limits<size_t>::max() ||
            headerSize > chunkSize || offsetBytes > chunkSize - headerSize ||
            stringsStart < headerSize + offsetBytes || stringsStart > chunkSize) {
            return core::Status::error(core::StatusCode::InvalidFormat, "Android string pool offsets are invalid");
        }
        const uint32_t stringsEnd = stylesStart == 0 ? chunkSize : stylesStart;
        if (stringsEnd < stringsStart || stringsEnd > chunkSize) {
            return core::Status::error(core::StatusCode::InvalidFormat, "Android string pool data bounds are invalid");
        }

        chunk_ = document.subspan(chunkOffset, chunkSize);
        stringsStart_ = stringsStart;
        stringsEnd_ = stringsEnd;
        offsets_.clear();
        offsets_.reserve(stringCount);
        for (uint32_t i = 0; i < stringCount; ++i) {
            const uint32_t offset = read32(chunk + headerSize + static_cast<size_t>(i) * 4u);
            if (offset >= stringsEnd_ - stringsStart_) {
                return core::Status::error(core::StatusCode::InvalidFormat, "Android string offset lies outside pool");
            }
            offsets_.push_back(offset);
        }
        return core::Status::ok();
    }

    std::optional<std::string> get(uint32_t index) const {
        if (index == kNoIndex || index >= offsets_.size()) return std::nullopt;
        const size_t start = static_cast<size_t>(stringsStart_) + offsets_[index];
        if (start >= stringsEnd_) return std::nullopt;
        return (flags_ & kUtf8Flag) != 0 ? decodeUtf8(start) : decodeUtf16(start);
    }

private:
    std::optional<std::string> decodeUtf8(size_t start) const {
        const auto utf16Length = decodeUtf8Length(chunk_, start);
        if (!utf16Length) return std::nullopt;
        size_t cursor = start + utf16Length->second;
        const auto byteLength = decodeUtf8Length(chunk_, cursor);
        if (!byteLength) return std::nullopt;
        cursor += byteLength->second;
        if (!rangeWithin(cursor, byteLength->first + 1ull, stringsEnd_)) return std::nullopt;
        if (chunk_[cursor + byteLength->first] != 0) return std::nullopt;
        return std::string(reinterpret_cast<const char*>(chunk_.data() + cursor), byteLength->first);
    }

    std::optional<std::string> decodeUtf16(size_t start) const {
        const auto length = decodeUtf16Length(chunk_, start);
        if (!length) return std::nullopt;
        size_t cursor = start + length->second;
        const uint64_t byteLength = static_cast<uint64_t>(length->first) * 2ull;
        if (byteLength > std::numeric_limits<size_t>::max() ||
            !rangeWithin(cursor, static_cast<size_t>(byteLength) + 2u, stringsEnd_)) return std::nullopt;

        std::string result;
        result.reserve(length->first);
        for (uint32_t i = 0; i < length->first; ++i) {
            uint32_t cp = read16(chunk_.data() + cursor + static_cast<size_t>(i) * 2u);
            if (cp >= 0xd800u && cp <= 0xdbffu) {
                if (++i >= length->first) return std::nullopt;
                const uint32_t low = read16(chunk_.data() + cursor + static_cast<size_t>(i) * 2u);
                if (low < 0xdc00u || low > 0xdfffu) return std::nullopt;
                cp = 0x10000u + ((cp - 0xd800u) << 10u) + (low - 0xdc00u);
            } else if (cp >= 0xdc00u && cp <= 0xdfffu) {
                return std::nullopt;
            }
            appendUtf8(result, cp);
        }
        if (read16(chunk_.data() + cursor + static_cast<size_t>(length->first) * 2u) != 0) {
            return std::nullopt;
        }
        return result;
    }

    std::span<const uint8_t> chunk_{};
    std::vector<uint32_t> offsets_;
    uint32_t flags_ = 0;
    uint32_t stringsStart_ = 0;
    uint32_t stringsEnd_ = 0;
};

struct Attribute {
    std::string name;
    std::string value;
    uint8_t dataType = 0;
    uint32_t data = 0;
};

std::optional<Attribute> decodeAttribute(const uint8_t* bytes, const StringPool& strings) {
    const uint32_t nameIndex = read32(bytes + 4);
    const uint32_t rawIndex = read32(bytes + 8);
    const uint16_t valueSize = read16(bytes + 12);
    const uint8_t dataType = bytes[15];
    const uint32_t data = read32(bytes + 16);
    if (valueSize < 8) return std::nullopt;
    const auto name = strings.get(nameIndex);
    if (!name) return std::nullopt;

    std::string value;
    if (rawIndex != kNoIndex) {
        const auto raw = strings.get(rawIndex);
        if (!raw) return std::nullopt;
        value = *raw;
    } else if (dataType == kTypeString) {
        const auto typed = strings.get(data);
        if (!typed) return std::nullopt;
        value = *typed;
    } else if (dataType == kTypeIntBoolean) {
        value = data == 0 ? "false" : "true";
    } else if (dataType == kTypeIntDec || dataType == kTypeIntHex || dataType == kTypeReference) {
        value = std::to_string(data);
    }
    return Attribute{*name, std::move(value), dataType, data};
}

const Attribute* findAttribute(const std::vector<Attribute>& attributes, std::string_view name) {
    const auto it = std::find_if(attributes.begin(), attributes.end(), [&](const Attribute& attr) {
        return attr.name == name;
    });
    return it == attributes.end() ? nullptr : &*it;
}

std::optional<uint64_t> integerAttribute(const Attribute* attr) {
    if (attr == nullptr) return std::nullopt;
    if (attr->dataType == kTypeIntDec || attr->dataType == kTypeIntHex ||
        attr->dataType == kTypeIntBoolean || attr->dataType == kTypeReference) {
        return attr->data;
    }
    if (attr->value.empty()) return std::nullopt;
    uint64_t value = 0;
    const char* begin = attr->value.data();
    const char* end = begin + attr->value.size();
    const auto result = std::from_chars(begin, end, value, 10);
    if (result.ec != std::errc{} || result.ptr != end) return std::nullopt;
    return value;
}

bool boolAttribute(const Attribute* attr) {
    if (attr == nullptr) return false;
    if (attr->dataType == kTypeIntBoolean) return attr->data != 0;
    return attr->value == "true" || attr->value == "1";
}

struct ComponentCandidate {
    bool active = false;
    size_t depth = 0;
    bool alias = false;
    bool exported = false;
    bool launcher = false;
    std::string name;
    std::string target;
};

struct IntentFilterState {
    bool active = false;
    size_t depth = 0;
    bool mainAction = false;
    bool launcherCategory = false;
};

core::Status parseStartElement(std::span<const uint8_t> document, size_t chunkOffset,
                               uint16_t headerSize, uint32_t chunkSize,
                               const StringPool& strings, size_t depth,
                               AndroidManifestInfo& out, ComponentCandidate& component,
                               IntentFilterState& filter) {
    if (headerSize < 16 || chunkSize < headerSize + 20 ||
        !rangeWithin(chunkOffset, chunkSize, document.size())) {
        return core::Status::error(core::StatusCode::InvalidFormat, "Android start-element chunk is invalid");
    }
    const size_t extOffset = chunkOffset + headerSize;
    const uint8_t* ext = document.data() + extOffset;
    const uint32_t nameIndex = read32(ext + 4);
    const uint16_t attributeStart = read16(ext + 8);
    const uint16_t attributeSize = read16(ext + 10);
    const uint16_t attributeCount = read16(ext + 12);
    if (attributeSize < kMinAttributeSize) {
        return core::Status::error(core::StatusCode::InvalidFormat, "Android XML attribute size is invalid");
    }
    const auto elementName = strings.get(nameIndex);
    if (!elementName) {
        return core::Status::error(core::StatusCode::InvalidFormat, "Android XML element name is invalid");
    }

    const size_t attributesOffset = extOffset + attributeStart;
    const uint64_t attributesBytes = static_cast<uint64_t>(attributeSize) * attributeCount;
    if (attributesBytes > std::numeric_limits<size_t>::max() ||
        attributesOffset < chunkOffset ||
        !rangeWithin(attributesOffset, static_cast<size_t>(attributesBytes), chunkOffset + chunkSize)) {
        return core::Status::error(core::StatusCode::InvalidFormat, "Android XML attributes exceed chunk bounds");
    }

    std::vector<Attribute> attributes;
    attributes.reserve(attributeCount);
    for (uint16_t i = 0; i < attributeCount; ++i) {
        const uint8_t* attribute = document.data() + attributesOffset + static_cast<size_t>(i) * attributeSize;
        const auto decoded = decodeAttribute(attribute, strings);
        if (!decoded) {
            return core::Status::error(core::StatusCode::InvalidFormat, "Android XML attribute is malformed");
        }
        attributes.push_back(*decoded);
    }

    if (*elementName == "manifest") {
        if (const auto* package = findAttribute(attributes, "package")) out.packageName = package->value;
        if (const auto* versionName = findAttribute(attributes, "versionName")) out.versionName = versionName->value;
        if (const auto versionCode = integerAttribute(findAttribute(attributes, "versionCode"))) {
            out.versionCode = *versionCode;
            out.hasVersionCode = true;
        }
    } else if (*elementName == "uses-sdk") {
        if (const auto value = integerAttribute(findAttribute(attributes, "minSdkVersion"));
            value && *value <= std::numeric_limits<uint32_t>::max()) {
            out.minSdk = static_cast<uint32_t>(*value);
            out.hasMinSdk = true;
        }
        if (const auto value = integerAttribute(findAttribute(attributes, "targetSdkVersion"));
            value && *value <= std::numeric_limits<uint32_t>::max()) {
            out.targetSdk = static_cast<uint32_t>(*value);
            out.hasTargetSdk = true;
        }
    } else if (*elementName == "application") {
        if (const auto* name = findAttribute(attributes, "name")) out.applicationClass = name->value;
    } else if (*elementName == "activity" || *elementName == "activity-alias") {
        component = {};
        component.active = true;
        component.depth = depth;
        component.alias = *elementName == "activity-alias";
        component.exported = boolAttribute(findAttribute(attributes, "exported"));
        if (const auto* name = findAttribute(attributes, "name")) component.name = name->value;
        if (const auto* target = findAttribute(attributes, "targetActivity")) component.target = target->value;
    } else if (*elementName == "intent-filter" && component.active) {
        filter = {};
        filter.active = true;
        filter.depth = depth;
    } else if (*elementName == "action" && filter.active) {
        if (const auto* name = findAttribute(attributes, "name")) {
            if (name->value == "android.intent.action.MAIN") filter.mainAction = true;
        }
    } else if (*elementName == "category" && filter.active) {
        if (const auto* name = findAttribute(attributes, "name")) {
            if (name->value == "android.intent.category.LAUNCHER") filter.launcherCategory = true;
        }
    }
    return core::Status::ok();
}

void closeElement(std::string_view elementName, size_t depth,
                  AndroidManifestInfo& out, ComponentCandidate& component,
                  IntentFilterState& filter) {
    if (elementName == "intent-filter" && filter.active && filter.depth == depth) {
        if (filter.mainAction && filter.launcherCategory) component.launcher = true;
        filter = {};
        return;
    }
    if ((elementName == "activity" || elementName == "activity-alias") &&
        component.active && component.depth == depth) {
        if (out.launchActivity.empty() && component.launcher && !component.name.empty()) {
            out.launchActivity = component.name;
            out.launchTargetActivity = component.target;
            out.launchIsAlias = component.alias;
            out.launchActivityExported = component.exported;
        }
        component = {};
        filter = {};
    }
}

}  // namespace

core::Status parseAndroidBinaryManifest(std::span<const uint8_t> bytes,
                                        AndroidManifestInfo& out) {
    out = {};
    if (bytes.size() < 8 || read16(bytes.data()) != kResXmlType) {
        return core::Status::error(core::StatusCode::InvalidFormat, "AndroidManifest.xml is not compiled binary XML");
    }
    const uint16_t rootHeaderSize = read16(bytes.data() + 2);
    const uint32_t rootSize = read32(bytes.data() + 4);
    if (rootHeaderSize < 8 || rootSize < rootHeaderSize || rootSize > bytes.size()) {
        return core::Status::error(core::StatusCode::InvalidFormat, "Android binary XML root bounds are invalid");
    }

    StringPool strings;
    bool hasStringPool = false;
    size_t cursor = rootHeaderSize;
    size_t depth = 0;
    ComponentCandidate component;
    IntentFilterState filter;

    while (cursor < rootSize) {
        if (!rangeWithin(cursor, 8, rootSize)) {
            return core::Status::error(core::StatusCode::InvalidFormat, "Android binary XML chunk header is truncated");
        }
        const uint16_t type = read16(bytes.data() + cursor);
        const uint16_t headerSize = read16(bytes.data() + cursor + 2);
        const uint32_t chunkSize = read32(bytes.data() + cursor + 4);
        if (headerSize < 8 || chunkSize < headerSize || !rangeWithin(cursor, chunkSize, rootSize)) {
            return core::Status::error(core::StatusCode::InvalidFormat, "Android binary XML chunk bounds are invalid");
        }

        if (type == kResStringPoolType) {
            if (hasStringPool) {
                return core::Status::error(core::StatusCode::InvalidFormat, "Android manifest contains multiple string pools");
            }
            const auto status = strings.parse(bytes.first(rootSize), cursor, headerSize, chunkSize);
            if (!status) return status;
            hasStringPool = true;
        } else if (type == kXmlStartElementType) {
            if (!hasStringPool) {
                return core::Status::error(core::StatusCode::InvalidFormat, "Android XML element precedes string pool");
            }
            const auto status = parseStartElement(bytes.first(rootSize), cursor, headerSize, chunkSize,
                                                  strings, depth, out, component, filter);
            if (!status) return status;
            ++depth;
        } else if (type == kXmlEndElementType) {
            if (!hasStringPool || headerSize < 16 || chunkSize < headerSize + 8 || depth == 0) {
                return core::Status::error(core::StatusCode::InvalidFormat, "Android end-element chunk is invalid");
            }
            const size_t extOffset = cursor + headerSize;
            const uint32_t nameIndex = read32(bytes.data() + extOffset + 4);
            const auto elementName = strings.get(nameIndex);
            if (!elementName) {
                return core::Status::error(core::StatusCode::InvalidFormat, "Android end-element name is invalid");
            }
            --depth;
            closeElement(*elementName, depth, out, component, filter);
        }
        cursor += chunkSize;
    }

    if (!hasStringPool || cursor != rootSize || depth != 0) {
        return core::Status::error(core::StatusCode::InvalidFormat, "Android binary XML document is structurally incomplete");
    }
    if (out.packageName.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat, "Android manifest is missing package name");
    }
    return core::Status::ok();
}

core::Status inspectAndroidManifest(const std::filesystem::path& apkPath,
                                    AndroidManifestInfo& out) {
    std::vector<uint8_t> manifest;
    auto status = readApkEntry(apkPath, "AndroidManifest.xml", kMaxManifestBytes, manifest);
    if (!status) return status;
    return parseAndroidBinaryManifest(manifest, out);
}

std::string resolveAndroidComponentName(std::string_view packageName,
                                        std::string_view componentName) {
    if (componentName.empty()) return {};
    if (componentName.front() == '.') return std::string(packageName) + std::string(componentName);
    if (componentName.find('.') == std::string_view::npos && !packageName.empty()) {
        return std::string(packageName) + "." + std::string(componentName);
    }
    return std::string(componentName);
}

}  // namespace mosaic::android
