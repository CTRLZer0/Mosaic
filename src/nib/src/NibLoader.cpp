#include <mosaic/nib/NibLoader.h>

#include <mosaic/core/PropertyList.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <type_traits>

namespace mosaic::nib {
namespace {

constexpr std::size_t kHeaderSize = 50;
constexpr std::size_t kMaximumArchiveBytes = 64U * 1024U * 1024U;
constexpr std::uint32_t kMaximumRecords = 1'000'000U;
constexpr std::uint32_t kMaximumStringBytes = 16U * 1024U * 1024U;

core::Status invalid(std::string message) {
    return core::Status::error(core::StatusCode::InvalidFormat, std::move(message));
}

class Reader final {
public:
    Reader(std::span<const std::uint8_t> bytes, std::size_t offset = 0) : bytes_(bytes), offset_(offset) {}

    [[nodiscard]] std::size_t offset() const noexcept { return offset_; }

    bool readU8(std::uint8_t& value) {
        if (offset_ >= bytes_.size()) return false;
        value = bytes_[offset_++];
        return true;
    }

    template <typename T>
    bool readLittle(T& value) {
        static_assert(std::is_integral_v<T>);
        using U = std::make_unsigned_t<T>;
        if (bytes_.size() - std::min(bytes_.size(), offset_) < sizeof(T)) return false;
        U raw = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i)
            raw |= static_cast<U>(bytes_[offset_ + i]) << (i * 8U);
        offset_ += sizeof(T);
        value = static_cast<T>(raw);
        return true;
    }

    bool readVarUInt(std::uint32_t& value) {
        value = 0;
        for (unsigned shift = 0; shift < 35; shift += 7) {
            std::uint8_t byte = 0;
            if (!readU8(byte)) return false;
            const std::uint32_t payload = byte & 0x7fU;
            if (shift >= 32U && payload != 0U) return false;
            value |= payload << std::min(shift, 31U);
            if ((byte & 0x80U) != 0U) return true;
        }
        return false;
    }

    bool readBytes(std::size_t length, std::span<const std::uint8_t>& out) {
        if (length > bytes_.size() - std::min(bytes_.size(), offset_)) return false;
        out = bytes_.subspan(offset_, length);
        offset_ += length;
        return true;
    }

private:
    std::span<const std::uint8_t> bytes_;
    std::size_t offset_ = 0;
};

bool readFileBounded(const std::filesystem::path& path, std::vector<std::uint8_t>& bytes) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) return false;
    const std::streamoff end = stream.tellg();
    if (end < 0 || static_cast<std::uint64_t>(end) > kMaximumArchiveBytes) return false;
    bytes.assign(static_cast<std::size_t>(end), 0U);
    stream.seekg(0);
    return bytes.empty() || static_cast<bool>(
        stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())));
}

bool rangeOrdered(std::uint32_t first, std::uint32_t second, std::size_t size) {
    return first >= kHeaderSize && first <= second && second <= size;
}

core::Status parseArchive(std::span<const std::uint8_t> bytes, NibArchive& out) {
    if (bytes.size() < kHeaderSize ||
        std::string_view(reinterpret_cast<const char*>(bytes.data()), 10) != "NIBArchive")
        return invalid("NIB archive has an invalid magic or truncated header");

    Reader header(bytes, 10);
    std::uint32_t objectCount = 0, objectOffset = 0;
    std::uint32_t keyCount = 0, keyOffset = 0;
    std::uint32_t valueCount = 0, valueOffset = 0;
    std::uint32_t classCount = 0, classOffset = 0;
    if (!header.readLittle(out.formatVersion) || !header.readLittle(out.coderVersion) ||
        !header.readLittle(objectCount) || !header.readLittle(objectOffset) ||
        !header.readLittle(keyCount) || !header.readLittle(keyOffset) ||
        !header.readLittle(valueCount) || !header.readLittle(valueOffset) ||
        !header.readLittle(classCount) || !header.readLittle(classOffset))
        return invalid("NIB archive header is truncated");
    if (out.formatVersion != 1U)
        return invalid("unsupported NIB archive format version");
    if (objectCount > kMaximumRecords || keyCount > kMaximumRecords ||
        valueCount > kMaximumRecords || classCount > kMaximumRecords)
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "NIB archive record count exceeds safety limit");
    if (!rangeOrdered(objectOffset, keyOffset, bytes.size()) ||
        !rangeOrdered(keyOffset, valueOffset, bytes.size()) ||
        !rangeOrdered(valueOffset, classOffset, bytes.size()))
        return invalid("NIB archive table offsets are invalid");

    out.objects.clear(); out.keys.clear(); out.values.clear(); out.classes.clear();
    out.objects.reserve(objectCount); out.keys.reserve(keyCount);
    out.values.reserve(valueCount); out.classes.reserve(classCount);

    Reader objects(bytes, objectOffset);
    for (std::uint32_t i = 0; i < objectCount; ++i) {
        NibObjectRecord record;
        if (!objects.readVarUInt(record.classIndex) || !objects.readVarUInt(record.valueIndex) ||
            !objects.readVarUInt(record.valueCount))
            return invalid("NIB object table is truncated");
        out.objects.push_back(record);
    }
    if (objects.offset() != keyOffset)
        return invalid("NIB object table does not end at the key table");

    Reader keys(bytes, keyOffset);
    for (std::uint32_t i = 0; i < keyCount; ++i) {
        std::uint32_t length = 0;
        std::span<const std::uint8_t> text;
        if (!keys.readVarUInt(length) || length > kMaximumStringBytes || !keys.readBytes(length, text))
            return invalid("NIB key table is truncated or oversized");
        out.keys.emplace_back(reinterpret_cast<const char*>(text.data()), text.size());
    }
    if (keys.offset() != valueOffset)
        return invalid("NIB key table does not end at the value table");

    Reader values(bytes, valueOffset);
    for (std::uint32_t i = 0; i < valueCount; ++i) {
        NibValue value;
        std::uint8_t type = 0;
        if (!values.readVarUInt(value.keyIndex) || !values.readU8(type) || type > 10U)
            return invalid("NIB value table contains an invalid record");
        value.type = static_cast<NibValueType>(type);
        if (value.keyIndex >= keyCount)
            return invalid("NIB value references an invalid key");
        switch (value.type) {
            case NibValueType::Int8: {
                std::uint8_t raw = 0; if (!values.readU8(raw)) return invalid("truncated NIB int8");
                value.storage = static_cast<std::int64_t>(static_cast<std::int8_t>(raw)); break;
            }
            case NibValueType::Int16: {
                std::int16_t raw = 0; if (!values.readLittle(raw)) return invalid("truncated NIB int16");
                value.storage = static_cast<std::int64_t>(raw); break;
            }
            case NibValueType::Int32: {
                std::int32_t raw = 0; if (!values.readLittle(raw)) return invalid("truncated NIB int32");
                value.storage = static_cast<std::int64_t>(raw); break;
            }
            case NibValueType::Int64: {
                std::int64_t raw = 0; if (!values.readLittle(raw)) return invalid("truncated NIB int64");
                value.storage = raw; break;
            }
            case NibValueType::True: value.storage = true; break;
            case NibValueType::False: value.storage = false; break;
            case NibValueType::Float: {
                std::uint32_t raw = 0; if (!values.readLittle(raw)) return invalid("truncated NIB float");
                value.storage = static_cast<double>(std::bit_cast<float>(raw)); break;
            }
            case NibValueType::Double: {
                std::uint64_t raw = 0; if (!values.readLittle(raw)) return invalid("truncated NIB double");
                value.storage = std::bit_cast<double>(raw); break;
            }
            case NibValueType::Data: {
                std::uint32_t length = 0; std::span<const std::uint8_t> data;
                if (!values.readVarUInt(length) || length > kMaximumArchiveBytes || !values.readBytes(length, data))
                    return invalid("truncated or oversized NIB data value");
                value.storage = NibValue::Data(data.begin(), data.end()); break;
            }
            case NibValueType::Nil: value.storage = std::monostate{}; break;
            case NibValueType::ObjectReference: {
                std::uint32_t reference = 0;
                if (!values.readLittle(reference) || reference >= objectCount)
                    return invalid("NIB value references an invalid object");
                value.storage = reference; break;
            }
        }
        out.values.push_back(std::move(value));
    }
    if (values.offset() != classOffset)
        return invalid("NIB value table does not end at the class table");

    Reader classes(bytes, classOffset);
    for (std::uint32_t i = 0; i < classCount; ++i) {
        std::uint32_t length = 0, extraCount = 0;
        if (!classes.readVarUInt(length) || !classes.readVarUInt(extraCount) ||
            length > kMaximumStringBytes || extraCount > kMaximumRecords)
            return invalid("NIB class table contains an invalid record");
        NibClassRecord record;
        record.extraValues.reserve(extraCount);
        for (std::uint32_t extra = 0; extra < extraCount; ++extra) {
            std::uint32_t value = 0;
            if (!classes.readLittle(value)) return invalid("NIB class extra values are truncated");
            record.extraValues.push_back(value);
        }
        std::span<const std::uint8_t> name;
        if (!classes.readBytes(length, name)) return invalid("NIB class name is truncated");
        record.name.assign(reinterpret_cast<const char*>(name.data()), name.size());
        out.classes.push_back(std::move(record));
    }

    for (const auto& object : out.objects) {
        if (object.classIndex >= out.classes.size() || object.valueIndex > out.values.size() ||
            object.valueCount > out.values.size() - object.valueIndex)
            return invalid("NIB object references an invalid class or value range");
    }
    return core::Status::ok();
}

} // namespace

std::optional<std::uint32_t> NibValue::objectReference() const noexcept {
    if (type != NibValueType::ObjectReference) return std::nullopt;
    if (const auto* value = std::get_if<std::uint32_t>(&storage)) return *value;
    return std::nullopt;
}

std::string_view NibArchive::className(std::size_t objectIndex) const noexcept {
    if (objectIndex >= objects.size()) return {};
    const auto classIndex = objects[objectIndex].classIndex;
    return classIndex < classes.size() ? std::string_view(classes[classIndex].name) : std::string_view{};
}

std::span<const NibValue> NibArchive::valuesForObject(std::size_t objectIndex) const noexcept {
    if (objectIndex >= objects.size()) return {};
    const auto& object = objects[objectIndex];
    if (object.valueIndex > values.size() || object.valueCount > values.size() - object.valueIndex) return {};
    return std::span<const NibValue>(values).subspan(object.valueIndex, object.valueCount);
}

std::vector<std::uint32_t> NibArchive::objectReferences(std::size_t objectIndex,
                                                        std::string_view key) const {
    std::vector<std::uint32_t> result;
    for (const auto& value : valuesForObject(objectIndex)) {
        if (value.keyIndex >= keys.size() || keys[value.keyIndex] != key) continue;
        if (const auto reference = value.objectReference()) result.push_back(*reference);
    }
    return result;
}

std::optional<std::string> NibArchive::stringObject(std::size_t objectIndex) const {
    if (className(objectIndex) != "NSString") return std::nullopt;
    for (const auto& value : valuesForObject(objectIndex)) {
        if (value.keyIndex >= keys.size() || keys[value.keyIndex] != "NS.bytes") continue;
        if (const auto* data = std::get_if<NibValue::Data>(&value.storage))
            return std::string(reinterpret_cast<const char*>(data->data()), data->size());
    }
    return std::nullopt;
}

std::optional<std::string> StoryboardManifest::nibNameForIdentifier(std::string_view identifier) const {
    const auto found = controllerNibNames.find(identifier);
    if (found == controllerNibNames.end()) return std::nullopt;
    return found->second;
}

core::Status NibLoader::load(const std::string& path, NibArchive& out) const {
    std::vector<std::uint8_t> bytes;
    if (!readFileBounded(path, bytes))
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open bounded NIB archive: " + path);
    NibArchive parsed;
    parsed.path = path;
    auto status = parseArchive(bytes, parsed);
    if (!status) return status;
    out = std::move(parsed);
    return core::Status::ok();
}

core::Status NibLoader::loadStoryboardManifest(const std::string& storyboardPath,
                                               StoryboardManifest& out) const {
    const std::filesystem::path info = std::filesystem::path(storyboardPath) / "Info.plist";
    std::vector<std::uint8_t> bytes;
    if (!readFileBounded(info, bytes))
        return core::Status::error(core::StatusCode::NotFound,
                                   "storyboard has no readable Info.plist: " + storyboardPath);
    if (bytes.size() < 8 || std::string_view(reinterpret_cast<const char*>(bytes.data()), 8) != "bplist00")
        return invalid("compiled storyboard Info.plist is not a binary property list");
    core::PropertyListValue root;
    auto status = core::parseBinaryPropertyList(bytes, root);
    if (!status) return status;
    const auto* dictionary = root.dictionary();
    if (!dictionary) return invalid("compiled storyboard Info.plist is not a dictionary");

    StoryboardManifest parsed;
    parsed.path = storyboardPath;
    parsed.designatedEntryPointIdentifier =
        core::propertyListString(*dictionary, "UIStoryboardDesignatedEntryPointIdentifier");
    if (parsed.designatedEntryPointIdentifier.empty())
        return invalid("compiled storyboard has no designated entry point");
    const auto* mappingValue = core::propertyListValue(*dictionary, "UIViewControllerIdentifiersToNibNames");
    if (mappingValue != nullptr) {
        if (const auto* mapping = mappingValue->dictionary()) {
            for (const auto& [identifier, value] : *mapping) {
                if (const auto* name = value.string()) parsed.controllerNibNames.emplace(identifier, *name);
            }
        }
    }
    if (!parsed.controllerNibNames.contains(parsed.designatedEntryPointIdentifier))
        return invalid("compiled storyboard entry point has no nib mapping");
    out = std::move(parsed);
    return core::Status::ok();
}

core::Status NibLoader::instantiate(const NibArchive& archive) const {
    return core::Status::error(core::StatusCode::Unsupported,
                               "NIB object materialization requires a runtime object factory: " + archive.path);
}

} // namespace mosaic::nib
