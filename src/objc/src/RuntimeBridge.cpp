#include <mosaic/objc/RuntimeBridge.h>

#include <dlfcn.h>
#include <objc/runtime.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <mosaic/core/Log.h>
#include <mosaic/core/Status.h>

namespace mosaic::objc {

namespace {

constexpr uint32_t kMethodEntrySizeMask = 0x0000fffcU;
constexpr uint32_t kSmallMethodListFlag = 0x80000000U;
constexpr uint32_t kDirectSelectorFlag = 0x40000000U;
constexpr uint64_t kClassDataPointerMask = 0x00007ffffffffff8ULL;
constexpr size_t kClassObjectSize = 40;
constexpr size_t kClassSuperclassOffset = 8;
constexpr size_t kClassDataOffset = 32;
constexpr size_t kClassROSize = 72;
constexpr size_t kClassRONameOffset = 24;
constexpr size_t kClassROMethodsOffset = 32;
constexpr size_t kClassROIvarsOffset = 48;

struct ClassDescriptor {
    uint64_t address = 0;
    uint64_t superclass = 0;
    std::string name;
    size_t methodCount = 0;
    size_t ivarCount = 0;
    uint64_t loadImplementation = 0;
};

struct MethodDescriptor {
    SEL selector = nullptr;
    std::string types;
    uint64_t implementation = 0;
};

struct CategoryDescriptor {
    uint64_t address = 0;
    uint64_t targetClass = 0;
    std::string name;
    std::vector<MethodDescriptor> instanceMethods;
    std::vector<MethodDescriptor> classMethods;
    uint64_t protocolList = 0;
};

struct ProtocolDescriptor {
    uint64_t address = 0;
    std::string name;
    uint64_t adoptedProtocolList = 0;
    std::vector<uint64_t> adoptedProtocols;
    std::vector<MethodDescriptor> requiredInstanceMethods;
    std::vector<MethodDescriptor> requiredClassMethods;
    std::vector<MethodDescriptor> optionalInstanceMethods;
    std::vector<MethodDescriptor> optionalClassMethods;
};

uint32_t readLittle32(std::span<const uint8_t> bytes, size_t offset) {
    uint32_t value = 0;
    for (unsigned int byte = 0; byte < 4; ++byte) {
        value |= static_cast<uint32_t>(bytes[offset + byte]) << (byte * 8U);
    }
    return value;
}

uint64_t readLittle64(std::span<const uint8_t> bytes, size_t offset) {
    uint64_t value = 0;
    for (unsigned int byte = 0; byte < 8; ++byte) {
        value |= static_cast<uint64_t>(bytes[offset + byte]) << (byte * 8U);
    }
    return value;
}

void writeLittle64(std::span<uint8_t> bytes, size_t offset, uint64_t value) {
    for (unsigned int byte = 0; byte < 8; ++byte) {
        bytes[offset + byte] = static_cast<uint8_t>(value >> (byte * 8U));
    }
}

core::Status runtimeOffset(const loader::MappedImage& image, uint64_t address, uint64_t size,
                           size_t& out, std::string_view description) {
    const auto offset = image.offsetForRuntimeAddress(address, size);
    if (!offset.has_value()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string(description) + " points outside guest memory");
    }
    out = *offset;
    return core::Status::ok();
}

core::Status guestString(const loader::MappedImage& image, uint64_t address, std::string& out,
                         std::string_view description) {
    size_t offset = 0;
    auto status = runtimeOffset(image, address, 1, offset, description);
    if (!status) {
        return status;
    }
    const auto remaining = image.bytes().subspan(offset);
    const auto* begin = reinterpret_cast<const char*>(remaining.data());
    const auto* terminator = static_cast<const char*>(std::memchr(begin, '\0', remaining.size()));
    if (terminator == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string(description) + " is not terminated");
    }
    out.assign(begin, terminator);
    return core::Status::ok();
}

std::optional<uint64_t> addRelativeOffset(uint64_t base, int32_t relative) {
    if (relative >= 0) {
        const auto positive = static_cast<uint64_t>(relative);
        if (base > std::numeric_limits<uint64_t>::max() - positive) {
            return std::nullopt;
        }
        return base + positive;
    }
    const auto magnitude = static_cast<uint64_t>(-static_cast<int64_t>(relative));
    if (base < magnitude) {
        return std::nullopt;
    }
    return base - magnitude;
}

core::Status parseMethodList(const loader::MappedImage& image, uint64_t listAddress,
                             std::vector<MethodDescriptor>& out,
                             bool requiresImplementation = true) {
    if (listAddress == 0) {
        return core::Status::ok();
    }
    size_t headerOffset = 0;
    auto status = runtimeOffset(image, listAddress, 8, headerOffset,
                                "Objective-C method list");
    if (!status) {
        return status;
    }
    const uint32_t flagsAndSize = readLittle32(image.bytes(), headerOffset);
    const uint32_t entrySize = flagsAndSize & kMethodEntrySizeMask;
    const uint32_t count = readLittle32(image.bytes(), headerOffset + 4);
    const bool small = (flagsAndSize & kSmallMethodListFlag) != 0;
    const bool directSelectors = (flagsAndSize & kDirectSelectorFlag) != 0;
    const uint32_t minimumEntrySize = small ? 12U : 24U;
    if (entrySize < minimumEntrySize ||
        count > (std::numeric_limits<uint64_t>::max() - 8U) / entrySize) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Objective-C method list has an invalid size");
    }
    const uint64_t byteCount = 8U + static_cast<uint64_t>(count) * entrySize;
    size_t listOffset = 0;
    status = runtimeOffset(image, listAddress, byteCount, listOffset,
                           "Objective-C method list");
    if (!status) {
        return status;
    }
    out.reserve(out.size() + count);
    for (uint32_t index = 0; index < count; ++index) {
        const size_t entryOffset = listOffset + 8U + static_cast<size_t>(index) * entrySize;
        const uint64_t entryAddress = listAddress + 8U + static_cast<uint64_t>(index) * entrySize;
        MethodDescriptor method;
        if (small) {
            const auto nameAddress = addRelativeOffset(
                entryAddress,
                static_cast<int32_t>(readLittle32(image.bytes(), entryOffset)));
            const auto typesAddress = addRelativeOffset(
                entryAddress + 4,
                static_cast<int32_t>(readLittle32(image.bytes(), entryOffset + 4)));
            const auto implementationAddress = addRelativeOffset(
                entryAddress + 8,
                static_cast<int32_t>(readLittle32(image.bytes(), entryOffset + 8)));
            if (!nameAddress.has_value() || !typesAddress.has_value() ||
                !implementationAddress.has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C relative method pointer overflows");
            }
            if (directSelectors) {
                std::string selectorName;
                status = guestString(image, *nameAddress, selectorName,
                                     "Objective-C direct selector");
                if (!status) {
                    return status;
                }
                method.selector = sel_registerName(selectorName.c_str());
            } else {
                size_t selectorOffset = 0;
                status = runtimeOffset(image, *nameAddress, sizeof(uint64_t), selectorOffset,
                                       "Objective-C selector reference");
                if (!status) {
                    return status;
                }
                method.selector = reinterpret_cast<SEL>(
                    readLittle64(image.bytes(), selectorOffset));
            }
            status = guestString(image, *typesAddress, method.types,
                                 "Objective-C method type encoding");
            if (!status) {
                return status;
            }
            method.implementation = *implementationAddress;
        } else {
            const uint64_t selector = readLittle64(image.bytes(), entryOffset);
            if (image.offsetForRuntimeAddress(selector).has_value()) {
                std::string selectorName;
                status = guestString(image, selector, selectorName,
                                     "Objective-C selector name");
                if (!status) {
                    return status;
                }
                method.selector = sel_registerName(selectorName.c_str());
            } else {
                method.selector = reinterpret_cast<SEL>(selector);
            }
            status = guestString(image, readLittle64(image.bytes(), entryOffset + 8),
                                 method.types, "Objective-C method type encoding");
            if (!status) {
                return status;
            }
            method.implementation = readLittle64(image.bytes(), entryOffset + 16);
        }
        if (method.selector == nullptr ||
            (requiresImplementation &&
             (method.implementation == 0 ||
              !image.offsetForRuntimeAddress(method.implementation).has_value()))) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Objective-C method has an invalid selector or IMP");
        }
        out.push_back(std::move(method));
    }
    return core::Status::ok();
}

core::Status listCount(const loader::MappedImage& image, uint64_t listAddress,
                       uint32_t minimumEntrySize, size_t& out,
                       std::string_view description) {
    if (listAddress == 0) {
        out = 0;
        return core::Status::ok();
    }
    size_t headerOffset = 0;
    auto status = runtimeOffset(image, listAddress, 8, headerOffset, description);
    if (!status) {
        return status;
    }
    const uint32_t rawEntrySize = readLittle32(image.bytes(), headerOffset);
    const uint32_t entrySize = rawEntrySize & kMethodEntrySizeMask;
    const uint32_t count = readLittle32(image.bytes(), headerOffset + 4);
    if (entrySize < minimumEntrySize ||
        count > (std::numeric_limits<uint64_t>::max() - 8U) / entrySize) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string(description) + " has an invalid size");
    }
    const uint64_t byteCount = 8U + static_cast<uint64_t>(count) * entrySize;
    size_t ignoredOffset = 0;
    status = runtimeOffset(image, listAddress, byteCount, ignoredOffset, description);
    if (!status) {
        return status;
    }
    out = count;
    return core::Status::ok();
}

core::Status parseClassRO(const loader::MappedImage& image, uint64_t classAddress,
                          std::string* name, size_t& methodCount, size_t* ivarCount) {
    size_t classOffset = 0;
    auto status = runtimeOffset(image, classAddress, kClassObjectSize, classOffset,
                                "Objective-C class object");
    if (!status) {
        return status;
    }
    const uint64_t dataAddress =
        readLittle64(image.bytes(), classOffset + kClassDataOffset) & kClassDataPointerMask;
    size_t roOffset = 0;
    status = runtimeOffset(image, dataAddress, kClassROSize, roOffset,
                           "Objective-C class metadata");
    if (!status) {
        return status;
    }
    if (name != nullptr) {
        status = guestString(image, readLittle64(image.bytes(), roOffset + kClassRONameOffset),
                             *name, "Objective-C class name");
        if (!status) {
            return status;
        }
    }
    status = listCount(image, readLittle64(image.bytes(), roOffset + kClassROMethodsOffset),
                       12, methodCount, "Objective-C method list");
    if (!status || ivarCount == nullptr) {
        return status;
    }
    return listCount(image, readLittle64(image.bytes(), roOffset + kClassROIvarsOffset), 32,
                     *ivarCount, "Objective-C ivar list");
}

core::Status parseClass(const loader::MappedImage& image, uint64_t classAddress,
                        ClassDescriptor& out) {
    size_t classOffset = 0;
    auto status = runtimeOffset(image, classAddress, kClassObjectSize, classOffset,
                                "Objective-C class object");
    if (!status) {
        return status;
    }
    ClassDescriptor descriptor;
    descriptor.address = classAddress;
    const uint64_t metaClassAddress = readLittle64(image.bytes(), classOffset);
    descriptor.superclass = readLittle64(image.bytes(), classOffset + kClassSuperclassOffset);
    status = parseClassRO(image, classAddress, &descriptor.name, descriptor.methodCount,
                          &descriptor.ivarCount);
    if (!status) {
        return status;
    }
    size_t classMethodCount = 0;
    status = parseClassRO(image, metaClassAddress, nullptr, classMethodCount, nullptr);
    if (!status) {
        return status;
    }
    descriptor.methodCount += classMethodCount;
    size_t metaClassOffset = 0;
    status = runtimeOffset(image, metaClassAddress, kClassObjectSize, metaClassOffset,
                           "Objective-C metaclass object");
    if (!status) {
        return status;
    }
    const uint64_t metaClassData =
        readLittle64(image.bytes(), metaClassOffset + kClassDataOffset) &
        kClassDataPointerMask;
    size_t metaClassROOffset = 0;
    status = runtimeOffset(image, metaClassData, kClassROSize, metaClassROOffset,
                           "Objective-C metaclass metadata");
    if (!status) {
        return status;
    }
    std::vector<MethodDescriptor> classMethods;
    status = parseMethodList(
        image,
        readLittle64(image.bytes(), metaClassROOffset + kClassROMethodsOffset),
        classMethods);
    if (!status) {
        return status;
    }
    const auto loadMethod = std::find_if(classMethods.begin(), classMethods.end(),
                                         [](const auto& method) {
        return std::string_view(sel_getName(method.selector)) == "load";
    });
    if (loadMethod != classMethods.end()) {
        descriptor.loadImplementation = loadMethod->implementation;
    }
    if (descriptor.name.empty() || descriptor.superclass == 0) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Objective-C root classes are not supported yet");
    }
    out = std::move(descriptor);
    return core::Status::ok();
}

core::Status collectClasses(const loader::MappedImage& image,
                            std::vector<ClassDescriptor>& out) {
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if (section.name != "__objc_classlist" && section.name != "__objc_nlclslist") {
                continue;
            }
            if (section.size % sizeof(uint64_t) != 0) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C class list has a partial pointer");
            }
            const auto sectionOffset =
                image.offsetForVMAddress(section.virtualAddress, section.size);
            if (!sectionOffset.has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C class list is outside guest memory");
            }
            for (uint64_t index = 0; index < section.size / sizeof(uint64_t); ++index) {
                const uint64_t classAddress = readLittle64(
                    image.bytes(), *sectionOffset + index * sizeof(uint64_t));
                if (classAddress == 0 ||
                    std::any_of(out.begin(), out.end(), [classAddress](const auto& candidate) {
                        return candidate.address == classAddress;
                    })) {
                    continue;
                }
                ClassDescriptor descriptor;
                auto status = parseClass(image, classAddress, descriptor);
                if (!status) {
                    return status;
                }
                out.push_back(std::move(descriptor));
            }
        }
    }
    return core::Status::ok();
}

core::Status parsePointerList(const loader::MappedImage& image, uint64_t listAddress,
                              std::vector<uint64_t>& out,
                              std::string_view description) {
    if (listAddress == 0) {
        return core::Status::ok();
    }
    size_t countOffset = 0;
    auto status = runtimeOffset(image, listAddress, sizeof(uint64_t), countOffset,
                                description);
    if (!status) {
        return status;
    }
    const uint64_t count = readLittle64(image.bytes(), countOffset);
    if (count > (std::numeric_limits<uint64_t>::max() - sizeof(uint64_t)) /
                    sizeof(uint64_t)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string(description) + " size overflows");
    }
    const uint64_t byteCount = sizeof(uint64_t) + count * sizeof(uint64_t);
    size_t listOffset = 0;
    status = runtimeOffset(image, listAddress, byteCount, listOffset, description);
    if (!status) {
        return status;
    }
    out.reserve(out.size() + static_cast<size_t>(count));
    for (uint64_t index = 0; index < count; ++index) {
        out.push_back(readLittle64(image.bytes(),
                                   listOffset + sizeof(uint64_t) +
                                       index * sizeof(uint64_t)));
    }
    return core::Status::ok();
}

core::Status parseProtocol(const loader::MappedImage& image, uint64_t protocolAddress,
                           ProtocolDescriptor& out) {
    size_t protocolOffset = 0;
    auto status = runtimeOffset(image, protocolAddress, 56, protocolOffset,
                                "Objective-C protocol metadata");
    if (!status) {
        return status;
    }
    ProtocolDescriptor descriptor;
    descriptor.address = protocolAddress;
    status = guestString(image, readLittle64(image.bytes(), protocolOffset + 8),
                         descriptor.name, "Objective-C protocol name");
    if (!status) {
        return status;
    }
    descriptor.adoptedProtocolList = readLittle64(image.bytes(), protocolOffset + 16);
    status = parsePointerList(image, descriptor.adoptedProtocolList,
                              descriptor.adoptedProtocols,
                              "Objective-C adopted protocol list");
    if (!status) {
        return status;
    }
    status = parseMethodList(image, readLittle64(image.bytes(), protocolOffset + 24),
                             descriptor.requiredInstanceMethods, false);
    if (!status) {
        return status;
    }
    status = parseMethodList(image, readLittle64(image.bytes(), protocolOffset + 32),
                             descriptor.requiredClassMethods, false);
    if (!status) {
        return status;
    }
    status = parseMethodList(image, readLittle64(image.bytes(), protocolOffset + 40),
                             descriptor.optionalInstanceMethods, false);
    if (!status) {
        return status;
    }
    status = parseMethodList(image, readLittle64(image.bytes(), protocolOffset + 48),
                             descriptor.optionalClassMethods, false);
    if (!status) {
        return status;
    }
    if (descriptor.name.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Objective-C protocol has no name");
    }
    out = std::move(descriptor);
    return core::Status::ok();
}

core::Status collectProtocols(const loader::MappedImage& image,
                              std::vector<ProtocolDescriptor>& out) {
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if (section.name != "__objc_protolist") {
                continue;
            }
            if (section.size % sizeof(uint64_t) != 0) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C protocol list has a partial pointer");
            }
            const auto sectionOffset =
                image.offsetForVMAddress(section.virtualAddress, section.size);
            if (!sectionOffset.has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C protocol list is outside guest memory");
            }
            for (uint64_t index = 0; index < section.size / sizeof(uint64_t); ++index) {
                const uint64_t protocolAddress = readLittle64(
                    image.bytes(), *sectionOffset + index * sizeof(uint64_t));
                if (protocolAddress == 0 ||
                    std::any_of(out.begin(), out.end(), [protocolAddress](const auto& candidate) {
                        return candidate.address == protocolAddress;
                    })) {
                    continue;
                }
                ProtocolDescriptor descriptor;
                auto status = parseProtocol(image, protocolAddress, descriptor);
                if (!status) {
                    return status;
                }
                out.push_back(std::move(descriptor));
            }
        }
    }
    return core::Status::ok();
}

core::Status parseCategory(const loader::MappedImage& image, uint64_t categoryAddress,
                           CategoryDescriptor& out) {
    size_t categoryOffset = 0;
    auto status = runtimeOffset(image, categoryAddress, 40, categoryOffset,
                                "Objective-C category metadata");
    if (!status) {
        return status;
    }
    CategoryDescriptor descriptor;
    descriptor.address = categoryAddress;
    status = guestString(image, readLittle64(image.bytes(), categoryOffset), descriptor.name,
                         "Objective-C category name");
    if (!status) {
        return status;
    }
    descriptor.targetClass = readLittle64(image.bytes(), categoryOffset + 8);
    status = parseMethodList(image, readLittle64(image.bytes(), categoryOffset + 16),
                             descriptor.instanceMethods);
    if (!status) {
        return status;
    }
    status = parseMethodList(image, readLittle64(image.bytes(), categoryOffset + 24),
                             descriptor.classMethods);
    if (!status) {
        return status;
    }
    descriptor.protocolList = readLittle64(image.bytes(), categoryOffset + 32);
    if (descriptor.name.empty() || descriptor.targetClass == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Objective-C category has no name or target class");
    }
    out = std::move(descriptor);
    return core::Status::ok();
}

core::Status collectCategories(const loader::MappedImage& image,
                               std::vector<CategoryDescriptor>& out) {
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if (section.name != "__objc_catlist" && section.name != "__objc_nlcatlist") {
                continue;
            }
            if (section.size % sizeof(uint64_t) != 0) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C category list has a partial pointer");
            }
            const auto sectionOffset =
                image.offsetForVMAddress(section.virtualAddress, section.size);
            if (!sectionOffset.has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C category list is outside guest memory");
            }
            for (uint64_t index = 0; index < section.size / sizeof(uint64_t); ++index) {
                const uint64_t categoryAddress = readLittle64(
                    image.bytes(), *sectionOffset + index * sizeof(uint64_t));
                if (categoryAddress == 0 ||
                    std::any_of(out.begin(), out.end(), [categoryAddress](const auto& candidate) {
                        return candidate.address == categoryAddress;
                    })) {
                    continue;
                }
                CategoryDescriptor descriptor;
                auto status = parseCategory(image, categoryAddress, descriptor);
                if (!status) {
                    return status;
                }
                out.push_back(std::move(descriptor));
            }
        }
    }
    return core::Status::ok();
}

void addProtocolMethods(Protocol* protocol, const std::vector<MethodDescriptor>& methods,
                        BOOL required, BOOL instance, ObjectiveCImageInfo& info) {
    for (const auto& method : methods) {
        protocol_addMethodDescription(protocol, method.selector, method.types.c_str(), required,
                                      instance);
        ++info.protocolMethodsRegistered;
    }
}

core::Status rewriteProtocolPointerList(
    loader::MappedImage& image, uint64_t listAddress,
    const std::unordered_map<uint64_t, Protocol*>& replacements) {
    if (listAddress == 0) {
        return core::Status::ok();
    }
    std::vector<uint64_t> pointers;
    auto status = parsePointerList(image, listAddress, pointers,
                                   "Objective-C protocol reference list");
    if (!status) {
        return status;
    }
    size_t listOffset = 0;
    status = runtimeOffset(image, listAddress,
                           sizeof(uint64_t) + pointers.size() * sizeof(uint64_t), listOffset,
                           "Objective-C protocol reference list");
    if (!status) {
        return status;
    }
    for (size_t index = 0; index < pointers.size(); ++index) {
        if (const auto replacement = replacements.find(pointers[index]);
            replacement != replacements.end()) {
            writeLittle64(image.mutableBytesForRelocation(),
                          listOffset + sizeof(uint64_t) + index * sizeof(uint64_t),
                          reinterpret_cast<uint64_t>(replacement->second));
        }
    }
    return core::Status::ok();
}

core::Status classProtocolListAddress(const loader::MappedImage& image, uint64_t classAddress,
                                      uint64_t& out) {
    size_t classOffset = 0;
    auto status = runtimeOffset(image, classAddress, kClassObjectSize, classOffset,
                                "Objective-C class object");
    if (!status) {
        return status;
    }
    const uint64_t dataAddress =
        readLittle64(image.bytes(), classOffset + kClassDataOffset) & kClassDataPointerMask;
    size_t roOffset = 0;
    status = runtimeOffset(image, dataAddress, kClassROSize, roOffset,
                           "Objective-C class metadata");
    if (!status) {
        return status;
    }
    out = readLittle64(image.bytes(), roOffset + 40);
    return core::Status::ok();
}

core::Status rewriteProtocolReferences(
    loader::MappedImage& image, const std::vector<ClassDescriptor>& classes,
    const std::vector<CategoryDescriptor>& categories,
    const std::vector<ProtocolDescriptor>& protocols,
    const std::unordered_map<uint64_t, Protocol*>& replacements) {
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if (section.name != "__objc_protolist" && section.name != "__objc_protorefs") {
                continue;
            }
            const auto sectionOffset =
                image.offsetForVMAddress(section.virtualAddress, section.size);
            if (!sectionOffset.has_value() || section.size % sizeof(uint64_t) != 0) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C protocol section is invalid");
            }
            for (uint64_t index = 0; index < section.size / sizeof(uint64_t); ++index) {
                const size_t pointerOffset = *sectionOffset + index * sizeof(uint64_t);
                const uint64_t original = readLittle64(image.bytes(), pointerOffset);
                if (const auto replacement = replacements.find(original);
                    replacement != replacements.end()) {
                    writeLittle64(image.mutableBytesForRelocation(), pointerOffset,
                                  reinterpret_cast<uint64_t>(replacement->second));
                }
            }
        }
    }
    for (const auto& descriptor : protocols) {
        auto status = rewriteProtocolPointerList(image, descriptor.adoptedProtocolList,
                                                 replacements);
        if (!status) {
            return status;
        }
    }
    for (const auto& descriptor : classes) {
        uint64_t protocolList = 0;
        auto status = classProtocolListAddress(image, descriptor.address, protocolList);
        if (!status) {
            return status;
        }
        status = rewriteProtocolPointerList(image, protocolList, replacements);
        if (!status) {
            return status;
        }
        size_t classOffset = 0;
        status = runtimeOffset(image, descriptor.address, kClassObjectSize, classOffset,
                               "Objective-C class object");
        if (!status) {
            return status;
        }
        const uint64_t metaClass = readLittle64(image.bytes(), classOffset);
        status = classProtocolListAddress(image, metaClass, protocolList);
        if (!status) {
            return status;
        }
        status = rewriteProtocolPointerList(image, protocolList, replacements);
        if (!status) {
            return status;
        }
    }
    for (const auto& descriptor : categories) {
        auto status = rewriteProtocolPointerList(image, descriptor.protocolList, replacements);
        if (!status) {
            return status;
        }
    }
    return core::Status::ok();
}

core::Status registerProtocols(loader::MappedImage& image,
                               const std::vector<ClassDescriptor>& classes,
                               const std::vector<CategoryDescriptor>& categories,
                               const std::vector<ProtocolDescriptor>& protocols,
                               ObjectiveCImageInfo& info) {
    struct Registration {
        Protocol* protocol = nullptr;
        bool registered = false;
        bool newlyAllocated = false;
    };
    std::unordered_map<uint64_t, Registration> registrations;
    std::unordered_map<uint64_t, Protocol*> replacements;
    for (const auto& descriptor : protocols) {
        Protocol* protocol = objc_getProtocol(descriptor.name.c_str());
        const bool existing = protocol != nullptr;
        if (!existing) {
            protocol = objc_allocateProtocol(descriptor.name.c_str());
        }
        if (protocol == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "Objective-C runtime could not allocate a guest protocol");
        }
        registrations.emplace(descriptor.address,
                              Registration{protocol, existing, !existing});
        replacements.emplace(descriptor.address, protocol);
    }

    size_t remaining = static_cast<size_t>(std::count_if(
        registrations.begin(), registrations.end(),
        [](const auto& entry) { return entry.second.newlyAllocated; }));
    while (remaining > 0) {
        bool madeProgress = false;
        for (const auto& descriptor : protocols) {
            auto& registration = registrations.at(descriptor.address);
            if (registration.registered) {
                continue;
            }
            bool dependenciesReady = true;
            for (const uint64_t adopted : descriptor.adoptedProtocols) {
                if (const auto dependency = registrations.find(adopted);
                    dependency != registrations.end() && !dependency->second.registered) {
                    dependenciesReady = false;
                    break;
                }
            }
            if (!dependenciesReady) {
                continue;
            }
            for (const uint64_t adopted : descriptor.adoptedProtocols) {
                Protocol* adoptedProtocol = reinterpret_cast<Protocol*>(adopted);
                if (const auto dependency = registrations.find(adopted);
                    dependency != registrations.end()) {
                    adoptedProtocol = dependency->second.protocol;
                }
                if (adoptedProtocol == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "Objective-C adopted protocol is unavailable");
                }
                protocol_addProtocol(registration.protocol, adoptedProtocol);
            }
            addProtocolMethods(registration.protocol, descriptor.requiredInstanceMethods, YES,
                               YES, info);
            addProtocolMethods(registration.protocol, descriptor.requiredClassMethods, YES, NO,
                               info);
            addProtocolMethods(registration.protocol, descriptor.optionalInstanceMethods, NO,
                               YES, info);
            addProtocolMethods(registration.protocol, descriptor.optionalClassMethods, NO, NO,
                               info);
            objc_registerProtocol(registration.protocol);
            registration.registered = true;
            ++info.protocolsRegistered;
            --remaining;
            madeProgress = true;
        }
        if (!madeProgress) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "Objective-C protocol dependency graph cannot be resolved");
        }
    }
    return rewriteProtocolReferences(image, classes, categories, protocols, replacements);
}

void installMethods(Class destination, const std::vector<MethodDescriptor>& methods,
                    ObjectiveCImageInfo& info) {
    for (const auto& method : methods) {
        class_replaceMethod(destination, method.selector,
                            reinterpret_cast<IMP>(method.implementation),
                            method.types.c_str());
        ++info.methodsRegistered;
    }
}

core::Status registerCategories(const loader::MappedImage& image,
                                const std::vector<CategoryDescriptor>& categories,
                                ObjectiveCImageInfo& info) {
    for (const auto& category : categories) {
        Class targetClass = reinterpret_cast<Class>(category.targetClass);
        Class metaClass = object_getClass(reinterpret_cast<id>(targetClass));
        if (metaClass == nullptr) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Objective-C category target class is unavailable");
        }
        installMethods(targetClass, category.instanceMethods, info);
        installMethods(metaClass, category.classMethods, info);
        std::vector<uint64_t> protocols;
        auto status = parsePointerList(image, category.protocolList, protocols,
                                       "Objective-C category protocol list");
        if (!status) {
            return status;
        }
        for (const uint64_t protocol : protocols) {
            auto* runtimeProtocol = reinterpret_cast<Protocol*>(protocol);
            if (runtimeProtocol == nullptr ||
                (!class_conformsToProtocol(targetClass, runtimeProtocol) &&
                 !class_addProtocol(targetClass, runtimeProtocol))) {
                return core::Status::error(core::StatusCode::InternalError,
                                           "Objective-C category protocol could not be installed");
            }
        }
        ++info.categoriesRegistered;
    }
    return core::Status::ok();
}

core::Status invokeLoadMethods(const std::vector<ClassDescriptor>& classes,
                               const std::vector<CategoryDescriptor>& categories,
                               ObjectiveCImageInfo& info) {
    using LoadMethod = void (*)(id, SEL);
    const SEL loadSelector = sel_registerName("load");
    std::unordered_map<uint64_t, bool> invokedClasses;
    for (const auto& descriptor : classes) {
        invokedClasses.emplace(descriptor.address, false);
    }
    size_t remaining = classes.size();
    while (remaining > 0) {
        bool madeProgress = false;
        for (const auto& descriptor : classes) {
            if (invokedClasses.at(descriptor.address)) {
                continue;
            }
            if (const auto superclass = invokedClasses.find(descriptor.superclass);
                superclass != invokedClasses.end() && !superclass->second) {
                continue;
            }
            if (descriptor.loadImplementation != 0) {
                reinterpret_cast<LoadMethod>(descriptor.loadImplementation)(
                    reinterpret_cast<id>(descriptor.address), loadSelector);
                ++info.loadMethodsInvoked;
            }
            invokedClasses.at(descriptor.address) = true;
            --remaining;
            madeProgress = true;
        }
        if (!madeProgress) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "Objective-C +load superclass graph cannot be resolved");
        }
    }
    for (const auto& category : categories) {
        const auto loadMethod = std::find_if(
            category.classMethods.begin(), category.classMethods.end(),
            [](const auto& method) {
                return std::string_view(sel_getName(method.selector)) == "load";
            });
        if (loadMethod == category.classMethods.end()) {
            continue;
        }
        reinterpret_cast<LoadMethod>(loadMethod->implementation)(
            reinterpret_cast<id>(category.targetClass), loadSelector);
        ++info.loadMethodsInvoked;
    }
    return core::Status::ok();
}

core::Status imageInfoAddress(const loader::MappedImage& image, uint64_t& out) {
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if (section.name != "__objc_imageinfo") {
                continue;
            }
            if (section.size < 8) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C image info is truncated");
            }
            const auto address = image.runtimeAddressForVMAddress(section.virtualAddress);
            if (address.has_value()) {
                out = *address;
                return core::Status::ok();
            }
        }
    }
    return core::Status::error(core::StatusCode::InvalidFormat,
                               "Objective-C classes require __objc_imageinfo");
}

}  // namespace

void initializeRuntimeBridge() {
    core::logMessage(core::LogLevel::Info, "objc", "native runtime bridge initialized");
}

bool hasNativeClass(std::string_view className) {
    return nativeClass(className) != nullptr;
}

void* nativeClass(std::string_view className) {
    const std::string name(className);
    return static_cast<void*>(objc_getClass(name.c_str()));
}

core::Status prepareImage(loader::MappedImage& image, ObjectiveCImageInfo& out) {
    ObjectiveCImageInfo prepared;
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if (section.name != "__objc_selrefs") {
                continue;
            }
            if (section.size % sizeof(uint64_t) != 0) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C selector section has a partial pointer");
            }
            const auto sectionOffset =
                image.offsetForVMAddress(section.virtualAddress, section.size);
            if (!sectionOffset.has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C selector section is outside guest memory");
            }
            for (uint64_t index = 0; index < section.size / sizeof(uint64_t); ++index) {
                const size_t pointerOffset = *sectionOffset + index * sizeof(uint64_t);
                const uint64_t stringAddress = readLittle64(image.bytes(), pointerOffset);
                if (stringAddress == 0) {
                    continue;
                }
                std::string selectorName;
                auto status = guestString(image, stringAddress, selectorName,
                                          "Objective-C selector name");
                if (!status) {
                    return status;
                }
                const SEL selector = sel_registerName(selectorName.c_str());
                writeLittle64(image.mutableBytesForRelocation(), pointerOffset,
                              reinterpret_cast<uint64_t>(selector));
                ++prepared.selectorsRegistered;
            }
        }
    }
    std::vector<ClassDescriptor> classes;
    auto status = collectClasses(image, classes);
    if (!status) {
        return status;
    }
    std::vector<CategoryDescriptor> categories;
    status = collectCategories(image, categories);
    if (!status) {
        return status;
    }
    std::vector<ProtocolDescriptor> protocols;
    status = collectProtocols(image, protocols);
    if (!status) {
        return status;
    }
    status = registerProtocols(image, classes, categories, protocols, prepared);
    if (!status) {
        return status;
    }
    out = prepared;
    return core::Status::ok();
}

core::Status registerImage(const loader::MappedImage& image, ObjectiveCImageInfo& info) {
    std::vector<ClassDescriptor> classes;
    auto status = collectClasses(image, classes);
    if (!status) {
        return status;
    }
    std::vector<CategoryDescriptor> categories;
    status = collectCategories(image, categories);
    if (!status) {
        return status;
    }
    if (!classes.empty()) {
        uint64_t objcImageInfo = 0;
        status = imageInfoAddress(image, objcImageInfo);
        if (!status) {
            return status;
        }
        using ReadClassPair = Class (*)(Class, const void*);
        auto* symbol = dlsym(RTLD_DEFAULT, "objc_readClassPair");
        if (symbol == nullptr) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "host Objective-C runtime lacks objc_readClassPair");
        }
        const auto readClassPair = reinterpret_cast<ReadClassPair>(symbol);
        std::unordered_map<uint64_t, bool> guestClasses;
        for (const auto& descriptor : classes) {
            guestClasses.emplace(descriptor.address, false);
        }

        size_t remaining = classes.size();
        while (remaining > 0) {
            bool madeProgress = false;
            for (const auto& descriptor : classes) {
                if (guestClasses.at(descriptor.address)) {
                    continue;
                }
                if (const auto superclass = guestClasses.find(descriptor.superclass);
                    superclass != guestClasses.end() && !superclass->second) {
                    continue;
                }
                if (objc_getClass(descriptor.name.c_str()) != nullptr) {
                    return core::Status::error(
                        core::StatusCode::Unsupported,
                        "Objective-C guest class conflicts with a host class");
                }
                Class guestClass = reinterpret_cast<Class>(descriptor.address);
                if (readClassPair(guestClass, reinterpret_cast<const void*>(objcImageInfo)) !=
                    guestClass) {
                    return core::Status::error(
                        core::StatusCode::InternalError,
                        "Objective-C runtime rejected a guest class pair");
                }
                guestClasses.at(descriptor.address) = true;
                ++info.classesRegistered;
                info.methodsRegistered += descriptor.methodCount;
                info.ivarsRegistered += descriptor.ivarCount;
                --remaining;
                madeProgress = true;
            }
            if (!madeProgress) {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "Objective-C guest superclass graph cannot be resolved");
            }
        }
    }
    status = registerCategories(image, categories, info);
    if (!status) {
        return status;
    }
    return invokeLoadMethods(classes, categories, info);
}

}  // namespace mosaic::objc
