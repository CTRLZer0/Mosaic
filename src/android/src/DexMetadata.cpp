/*
 * Mosaic — DEX class/method metadata resolver implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: parses fixed DEX metadata tables and encoded class_data with strict
 *         bounds/ULEB128 checks, exposing only the definitions needed by the
 *         Android semantic runtime.
 * AOSP references: platform/art/libdexfile/dex/dex_file.* and dex_file_types.h.
 * Changelog:
 * - 2026-08-31: initial class/prototype/method and multidex resolution.
 */
#include <mosaic/android/DexMetadata.h>

#include <mosaic/android/ApkPackage.h>
#include <mosaic/android/DexFile.h>

#include <algorithm>
#include <array>
#include <limits>
#include <string>
#include <utility>

namespace mosaic::android {
namespace {

constexpr uint32_t kNoIndex = 0xffffffffu;
constexpr size_t kMaximumDexBytes = 256u * 1024u * 1024u;
constexpr size_t kMaximumMetadataStringBytes = 1024u * 1024u;

constexpr size_t kStringIdsSizeOffset = 56;
constexpr size_t kStringIdsOffsetOffset = 60;
constexpr size_t kTypeIdsSizeOffset = 64;
constexpr size_t kTypeIdsOffsetOffset = 68;
constexpr size_t kProtoIdsSizeOffset = 72;
constexpr size_t kProtoIdsOffsetOffset = 76;
constexpr size_t kMethodIdsSizeOffset = 88;
constexpr size_t kMethodIdsOffsetOffset = 92;
constexpr size_t kClassDefsSizeOffset = 96;
constexpr size_t kClassDefsOffsetOffset = 100;

uint16_t read16(const uint8_t* bytes) noexcept {
    return static_cast<uint16_t>(bytes[0]) |
           (static_cast<uint16_t>(bytes[1]) << 8u);
}

uint32_t read32(const uint8_t* bytes) noexcept {
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8u) |
           (static_cast<uint32_t>(bytes[2]) << 16u) |
           (static_cast<uint32_t>(bytes[3]) << 24u);
}

bool rangeWithin(size_t offset, size_t length, size_t total) noexcept {
    return offset <= total && length <= total - offset;
}

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status notFound(std::string_view message) {
    return core::Status::error(core::StatusCode::NotFound, message);
}

bool readUleb128(std::span<const uint8_t> bytes,
                 size_t& cursor,
                 uint32_t& value) noexcept {
    uint32_t result = 0;
    for (uint32_t index = 0; index < 5; ++index) {
        if (cursor >= bytes.size()) return false;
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

core::Status readDexString(std::span<const uint8_t> dex,
                           uint32_t stringIndex,
                           std::string& out) {
    out.clear();
    const uint32_t stringCount = read32(dex.data() + kStringIdsSizeOffset);
    const uint32_t stringOffset = read32(dex.data() + kStringIdsOffsetOffset);
    if (stringIndex >= stringCount) return invalid("DEX string index exceeds string_ids");

    const uint64_t itemOffset64 = static_cast<uint64_t>(stringOffset) +
                                  static_cast<uint64_t>(stringIndex) * 4u;
    if (itemOffset64 > std::numeric_limits<size_t>::max() ||
        !rangeWithin(static_cast<size_t>(itemOffset64), 4, dex.size())) {
        return invalid("DEX string_id item exceeds file bounds");
    }
    const uint32_t dataOffset = read32(dex.data() + static_cast<size_t>(itemOffset64));
    if (dataOffset >= dex.size()) return invalid("DEX string_data offset exceeds file bounds");

    size_t cursor = dataOffset;
    uint32_t utf16Length = 0;
    if (!readUleb128(dex, cursor, utf16Length)) {
        return invalid("DEX string_data has malformed UTF-16 length");
    }
    (void)utf16Length;

    const size_t begin = cursor;
    while (cursor < dex.size() && dex[cursor] != 0) {
        if (cursor - begin >= kMaximumMetadataStringBytes) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "DEX metadata string exceeds runtime limit");
        }
        ++cursor;
    }
    if (cursor >= dex.size()) return invalid("DEX string_data is not NUL terminated");
    out.assign(reinterpret_cast<const char*>(dex.data() + begin), cursor - begin);
    return core::Status::ok();
}

core::Status readTypeDescriptor(std::span<const uint8_t> dex,
                                uint32_t typeIndex,
                                std::string& out) {
    const uint32_t typeCount = read32(dex.data() + kTypeIdsSizeOffset);
    const uint32_t typeOffset = read32(dex.data() + kTypeIdsOffsetOffset);
    if (typeIndex >= typeCount) return invalid("DEX type index exceeds type_ids");

    const uint64_t itemOffset64 = static_cast<uint64_t>(typeOffset) +
                                  static_cast<uint64_t>(typeIndex) * 4u;
    if (itemOffset64 > std::numeric_limits<size_t>::max() ||
        !rangeWithin(static_cast<size_t>(itemOffset64), 4, dex.size())) {
        return invalid("DEX type_id item exceeds file bounds");
    }
    const uint32_t descriptorIndex = read32(dex.data() + static_cast<size_t>(itemOffset64));
    return readDexString(dex, descriptorIndex, out);
}

core::Status readPrototypeDescriptor(std::span<const uint8_t> dex,
                                     uint32_t protoIndex,
                                     std::string& out) {
    out.clear();
    const uint32_t protoCount = read32(dex.data() + kProtoIdsSizeOffset);
    const uint32_t protoOffset = read32(dex.data() + kProtoIdsOffsetOffset);
    if (protoIndex >= protoCount) return invalid("DEX proto index exceeds proto_ids");

    const uint64_t itemOffset64 = static_cast<uint64_t>(protoOffset) +
                                  static_cast<uint64_t>(protoIndex) * 12u;
    if (itemOffset64 > std::numeric_limits<size_t>::max() ||
        !rangeWithin(static_cast<size_t>(itemOffset64), 12, dex.size())) {
        return invalid("DEX proto_id item exceeds file bounds");
    }
    const size_t itemOffset = static_cast<size_t>(itemOffset64);
    const uint32_t returnTypeIndex = read32(dex.data() + itemOffset + 4);
    const uint32_t parametersOffset = read32(dex.data() + itemOffset + 8);

    out.push_back('(');
    if (parametersOffset != 0) {
        if ((parametersOffset & 3u) != 0 || !rangeWithin(parametersOffset, 4, dex.size())) {
            return invalid("DEX prototype type_list has invalid offset");
        }
        const uint32_t parameterCount = read32(dex.data() + parametersOffset);
        const uint64_t byteCount = static_cast<uint64_t>(parameterCount) * 2u;
        if (byteCount > std::numeric_limits<size_t>::max() ||
            !rangeWithin(static_cast<size_t>(parametersOffset) + 4,
                         static_cast<size_t>(byteCount), dex.size())) {
            return invalid("DEX prototype parameter list exceeds file bounds");
        }
        for (uint32_t index = 0; index < parameterCount; ++index) {
            const uint16_t typeIndex = read16(
                dex.data() + parametersOffset + 4 + static_cast<size_t>(index) * 2u);
            std::string descriptor;
            auto status = readTypeDescriptor(dex, typeIndex, descriptor);
            if (!status) return status;
            if (out.size() + descriptor.size() > kMaximumMetadataStringBytes) {
                return core::Status::error(core::StatusCode::Unsupported,
                                           "DEX prototype descriptor exceeds runtime limit");
            }
            out.append(descriptor);
        }
    }
    out.push_back(')');

    std::string returnDescriptor;
    auto status = readTypeDescriptor(dex, returnTypeIndex, returnDescriptor);
    if (!status) return status;
    if (out.size() + returnDescriptor.size() > kMaximumMetadataStringBytes) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "DEX prototype descriptor exceeds runtime limit");
    }
    out.append(returnDescriptor);
    return core::Status::ok();
}

core::Status classDefinitionValidated(std::span<const uint8_t> dex,
                                      std::string_view descriptor,
                                      DexClassDefinition& out) {
    const uint32_t classCount = read32(dex.data() + kClassDefsSizeOffset);
    const uint32_t classOffset = read32(dex.data() + kClassDefsOffsetOffset);
    for (uint32_t index = 0; index < classCount; ++index) {
        const size_t itemOffset = static_cast<size_t>(classOffset) +
                                  static_cast<size_t>(index) * 32u;
        if (!rangeWithin(itemOffset, 32, dex.size())) {
            return invalid("DEX class_def item exceeds file bounds");
        }

        const uint32_t classIndex = read32(dex.data() + itemOffset);
        std::string candidateDescriptor;
        auto status = readTypeDescriptor(dex, classIndex, candidateDescriptor);
        if (!status) return status;
        if (candidateDescriptor != descriptor) continue;

        DexClassDefinition found;
        found.classIndex = classIndex;
        found.accessFlags = read32(dex.data() + itemOffset + 4);
        found.classDataOffset = read32(dex.data() + itemOffset + 24);
        found.descriptor = std::move(candidateDescriptor);

        const uint32_t superclassIndex = read32(dex.data() + itemOffset + 8);
        if (superclassIndex != kNoIndex) {
            status = readTypeDescriptor(dex, superclassIndex, found.superclassDescriptor);
            if (!status) return status;
        }
        if (found.classDataOffset >= dex.size() && found.classDataOffset != 0) {
            return invalid("DEX class_data offset exceeds file bounds");
        }
        out = std::move(found);
        return core::Status::ok();
    }
    return notFound("DEX class definition was not found");
}

core::Status methodIdentity(std::span<const uint8_t> dex,
                            uint32_t methodIndex,
                            uint32_t expectedClassIndex,
                            std::string& classDescriptor,
                            std::string& name,
                            std::string& prototype) {
    const uint32_t methodCount = read32(dex.data() + kMethodIdsSizeOffset);
    const uint32_t methodOffset = read32(dex.data() + kMethodIdsOffsetOffset);
    if (methodIndex >= methodCount) return invalid("DEX encoded method index exceeds method_ids");

    const size_t itemOffset = static_cast<size_t>(methodOffset) +
                              static_cast<size_t>(methodIndex) * 8u;
    if (!rangeWithin(itemOffset, 8, dex.size())) {
        return invalid("DEX method_id item exceeds file bounds");
    }
    const uint16_t classIndex = read16(dex.data() + itemOffset);
    const uint16_t protoIndex = read16(dex.data() + itemOffset + 2);
    const uint32_t nameIndex = read32(dex.data() + itemOffset + 4);
    if (classIndex != expectedClassIndex) {
        return invalid("DEX class_data references a method owned by another class");
    }

    auto status = readTypeDescriptor(dex, classIndex, classDescriptor);
    if (!status) return status;
    status = readDexString(dex, nameIndex, name);
    if (!status) return status;
    return readPrototypeDescriptor(dex, protoIndex, prototype);
}

core::Status skipEncodedFields(std::span<const uint8_t> dex,
                               size_t& cursor,
                               uint32_t count) {
    uint64_t currentIndex = 0;
    for (uint32_t index = 0; index < count; ++index) {
        uint32_t difference = 0;
        uint32_t accessFlags = 0;
        if (!readUleb128(dex, cursor, difference) ||
            !readUleb128(dex, cursor, accessFlags)) {
            return invalid("DEX encoded_field list is truncated or malformed");
        }
        (void)accessFlags;
        currentIndex += difference;
        if (currentIndex > std::numeric_limits<uint32_t>::max()) {
            return invalid("DEX encoded_field index overflows 32-bit range");
        }
    }
    return core::Status::ok();
}

core::Status scanEncodedMethods(std::span<const uint8_t> dex,
                                size_t& cursor,
                                uint32_t count,
                                uint32_t expectedClassIndex,
                                bool direct,
                                std::string_view wantedName,
                                std::string_view wantedPrototype,
                                DexMethodDefinition& out,
                                bool& found) {
    uint64_t currentIndex = 0;
    const uint32_t methodCount = read32(dex.data() + kMethodIdsSizeOffset);
    for (uint32_t index = 0; index < count; ++index) {
        uint32_t difference = 0;
        uint32_t accessFlags = 0;
        uint32_t codeOffset = 0;
        if (!readUleb128(dex, cursor, difference) ||
            !readUleb128(dex, cursor, accessFlags) ||
            !readUleb128(dex, cursor, codeOffset)) {
            return invalid("DEX encoded_method list is truncated or malformed");
        }
        currentIndex += difference;
        if (currentIndex >= methodCount) {
            return invalid("DEX encoded_method index exceeds method_ids");
        }
        if (codeOffset != 0 && ((codeOffset & 3u) != 0 || codeOffset >= dex.size())) {
            return invalid("DEX encoded_method code_off is invalid");
        }

        std::string classDescriptor;
        std::string name;
        std::string prototype;
        auto status = methodIdentity(dex, static_cast<uint32_t>(currentIndex),
                                     expectedClassIndex,
                                     classDescriptor, name, prototype);
        if (!status) return status;
        if (!found && name == wantedName && prototype == wantedPrototype) {
            DexMethodDefinition method;
            method.methodIndex = static_cast<uint32_t>(currentIndex);
            method.accessFlags = accessFlags;
            method.codeOffset = codeOffset;
            method.direct = direct;
            method.classDescriptor = std::move(classDescriptor);
            method.name = std::move(name);
            method.prototypeDescriptor = std::move(prototype);
            out = std::move(method);
            found = true;
        }
    }
    return core::Status::ok();
}

}  // namespace

core::Status makeDexTypeDescriptor(std::string_view javaName,
                                   std::string& out) {
    out.clear();
    if (javaName.empty()) return invalid("Android class name is empty");
    if (javaName.find('\0') != std::string_view::npos) {
        return invalid("Android class name contains NUL");
    }

    const auto primitive = [](char value) noexcept {
        constexpr std::string_view primitives = "VZBSCIJFD";
        return primitives.find(value) != std::string_view::npos;
    };
    if (javaName.size() == 1 && primitive(javaName.front())) {
        out.assign(javaName);
        return core::Status::ok();
    }
    if (javaName.front() == '[') {
        if (javaName.size() < 2) return invalid("DEX array descriptor is incomplete");
        out.assign(javaName);
        return core::Status::ok();
    }
    if (javaName.front() == 'L') {
        if (javaName.size() < 3 || javaName.back() != ';') {
            return invalid("DEX object descriptor is malformed");
        }
        out.assign(javaName);
        return core::Status::ok();
    }
    if (javaName.front() == '.' || javaName.front() == '/' ||
        javaName.back() == '.' || javaName.back() == '/' ||
        javaName.find(';') != std::string_view::npos ||
        javaName.find('[') != std::string_view::npos) {
        return invalid("Android binary class name is malformed");
    }

    out.reserve(javaName.size() + 2);
    out.push_back('L');
    char previous = 0;
    for (char character : javaName) {
        if ((character == '.' || character == '/') &&
            (previous == '.' || previous == '/')) {
            out.clear();
            return invalid("Android binary class name contains an empty segment");
        }
        out.push_back(character == '.' ? '/' : character);
        previous = character;
    }
    out.push_back(';');
    return core::Status::ok();
}

core::Status findDexClassDefinition(std::span<const uint8_t> dex,
                                    std::string_view classDescriptor,
                                    DexClassDefinition& out) {
    out = {};
    DexFileInfo info;
    auto status = inspectDex(dex, info);
    if (!status) return status;
    if (classDescriptor.empty()) return invalid("DEX class descriptor lookup is empty");
    return classDefinitionValidated(dex, classDescriptor, out);
}

core::Status findDexDefinedMethod(std::span<const uint8_t> dex,
                                  std::string_view classDescriptor,
                                  std::string_view methodName,
                                  std::string_view prototypeDescriptor,
                                  DexMethodDefinition& out) {
    out = {};
    DexFileInfo info;
    auto status = inspectDex(dex, info);
    if (!status) return status;
    if (classDescriptor.empty() || methodName.empty() || prototypeDescriptor.empty()) {
        return invalid("DEX method lookup requires class, name and prototype");
    }

    DexClassDefinition klass;
    status = classDefinitionValidated(dex, classDescriptor, klass);
    if (!status) return status;
    if (klass.classDataOffset == 0) return notFound("DEX class contains no encoded methods");

    size_t cursor = klass.classDataOffset;
    uint32_t staticFieldCount = 0;
    uint32_t instanceFieldCount = 0;
    uint32_t directMethodCount = 0;
    uint32_t virtualMethodCount = 0;
    if (!readUleb128(dex, cursor, staticFieldCount) ||
        !readUleb128(dex, cursor, instanceFieldCount) ||
        !readUleb128(dex, cursor, directMethodCount) ||
        !readUleb128(dex, cursor, virtualMethodCount)) {
        return invalid("DEX class_data header is truncated or malformed");
    }

    status = skipEncodedFields(dex, cursor, staticFieldCount);
    if (!status) return status;
    status = skipEncodedFields(dex, cursor, instanceFieldCount);
    if (!status) return status;

    bool found = false;
    status = scanEncodedMethods(dex, cursor, directMethodCount, klass.classIndex, true,
                                methodName, prototypeDescriptor, out, found);
    if (!status) return status;
    status = scanEncodedMethods(dex, cursor, virtualMethodCount, klass.classIndex, false,
                                methodName, prototypeDescriptor, out, found);
    if (!status) return status;
    if (!found) return notFound("DEX defined method was not found");
    return core::Status::ok();
}

core::Status findDexDefinedMethodFromApk(const std::filesystem::path& apkPath,
                                         const std::vector<std::string>& dexEntries,
                                         std::string_view classDescriptor,
                                         std::string_view methodName,
                                         std::string_view prototypeDescriptor,
                                         DexApkMethodDefinition& out) {
    out = {};
    if (dexEntries.empty()) return invalid("multidex lookup received no DEX entries");

    for (const auto& entry : dexEntries) {
        std::vector<uint8_t> dex;
        auto status = readApkEntry(apkPath, entry, kMaximumDexBytes, dex);
        if (!status) return status;

        DexMethodDefinition method;
        status = findDexDefinedMethod(dex, classDescriptor, methodName,
                                      prototypeDescriptor, method);
        if (status) {
            out.dexEntryName = entry;
            out.method = std::move(method);
            return core::Status::ok();
        }
        if (status.code != core::StatusCode::NotFound) return status;
    }
    return notFound("method was not found in any APK DEX member");
}

}  // namespace mosaic::android
