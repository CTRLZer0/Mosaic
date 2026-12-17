// Mosaic — Objective-C guest metadata decoding.
// SPDX-License-Identifier: AGPL-3.0-only
#include "RuntimeBridgeInternal.h"

#if defined(_WIN32) && defined(MOSAIC_USE_LIBOBJC2)
#include "LibObjC2ABI.h"
#endif

#include <algorithm>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <unordered_set>

namespace mosaic::objc::detail {

#if defined(_WIN32) && defined(MOSAIC_USE_LIBOBJC2)
namespace {
std::mutex& selectorRegistryMutex() {
    static auto* value = new std::mutex;
    return *value;
}

std::unordered_set<SEL>& selectorRegistry() {
    static auto* value = new std::unordered_set<SEL>;
    return *value;
}
} // namespace
#endif

SEL registerSelectorName(std::string_view value) {
#if defined(__APPLE__)
    const std::string name(value);
    return sel_registerName(name.c_str());
#elif defined(_WIN32) && defined(MOSAIC_USE_LIBOBJC2)
    libobjc2::ensureRuntimeInitialized();
    const std::string name(value);
    SEL selector = reinterpret_cast<SEL>(libobjc2::sel_registerName(name.c_str()));
    if (selector != nullptr) {
        std::lock_guard lock(selectorRegistryMutex());
        selectorRegistry().insert(selector);
    }
    return selector;
#else
    static std::mutex mutex;
    static auto* selectors = new std::unordered_set<std::string>;
    std::lock_guard lock(mutex);
    const auto [entry, inserted] = selectors->emplace(value);
    (void)inserted;
    return reinterpret_cast<SEL>(const_cast<char*>(entry->c_str()));
#endif
}

void rememberSelector(SEL selector) {
    if (selector == nullptr) return;
#if defined(_WIN32) && defined(MOSAIC_USE_LIBOBJC2)
    std::lock_guard lock(selectorRegistryMutex());
    selectorRegistry().insert(selector);
#else
    (void)selector;
#endif
}

bool isRegisteredSelector(SEL selector) {
    if (selector == nullptr) return false;
#if defined(_WIN32) && defined(MOSAIC_USE_LIBOBJC2)
    std::lock_guard lock(selectorRegistryMutex());
    return selectorRegistry().contains(selector);
#else
    return true;
#endif
}

const char* selectorName(SEL selector) {
#if defined(__APPLE__)
    return selector != nullptr ? sel_getName(selector) : "";
#elif defined(_WIN32) && defined(MOSAIC_USE_LIBOBJC2)
    libobjc2::ensureRuntimeInitialized();
    return selector != nullptr
        ? libobjc2::sel_getName(reinterpret_cast<libobjc2::Selector>(selector)) : "";
#else
    return selector != nullptr ? reinterpret_cast<const char*>(selector) : "";
#endif
}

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
                method.selector = registerSelectorName(selectorName.c_str());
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
                method.selector = registerSelectorName(selectorName.c_str());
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
    descriptor.metaClassAddress = metaClassAddress;
    descriptor.superclass = readLittle64(image.bytes(), classOffset + kClassSuperclassOffset);
    status = parseClassRO(image, classAddress, &descriptor.name, descriptor.methodCount,
                          &descriptor.ivarCount);
    if (!status) {
        return status;
    }
    const uint64_t classData =
        readLittle64(image.bytes(), classOffset + kClassDataOffset) & kClassDataPointerMask;
    size_t classROOffset = 0;
    status = runtimeOffset(image, classData, kClassROSize, classROOffset,
                           "Objective-C class metadata");
    if (!status) {
        return status;
    }
    status = parsePointerList(image, readLittle64(image.bytes(), classROOffset + 40),
                              descriptor.protocols,
                              "Objective-C class protocol list");
    if (!status) {
        return status;
    }
    descriptor.classROAddress = classData;
    descriptor.instanceStart = readLittle32(image.bytes(), classROOffset + 4);
    descriptor.instanceSize = readLittle32(image.bytes(), classROOffset + 8);
    const uint64_t ivarsAddress =
        readLittle64(image.bytes(), classROOffset + kClassROIvarsOffset);
    if (ivarsAddress != 0) {
        size_t ivarHeaderOffset = 0;
        status = runtimeOffset(image, ivarsAddress, 8, ivarHeaderOffset,
                               "Objective-C ivar list");
        if (!status) return status;
        const uint32_t ivarEntrySize = readLittle32(image.bytes(), ivarHeaderOffset);
        const uint32_t ivarCount = readLittle32(image.bytes(), ivarHeaderOffset + 4);
        if (ivarEntrySize < 32 || ivarCount > 0x10000U) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Objective-C ivar list has an invalid size");
        }
        const uint64_t ivarBytes = 8ULL + static_cast<uint64_t>(ivarCount) * ivarEntrySize;
        size_t ignoredIvarOffset = 0;
        status = runtimeOffset(image, ivarsAddress, ivarBytes, ignoredIvarOffset,
                               "Objective-C ivar list");
        if (!status) return status;
        descriptor.ivarLayout.reserve(ivarCount);
        for (uint32_t index = 0; index < ivarCount; ++index) {
            const size_t entryOffset =
                ivarHeaderOffset + 8U + static_cast<size_t>(index) * ivarEntrySize;
            const uint64_t offsetAddress = readLittle64(image.bytes(), entryOffset);
            if (offsetAddress == 0) continue;
            const uint32_t alignmentRaw = readLittle32(image.bytes(), entryOffset + 24);
            uint32_t alignment = 8U;
            if (alignmentRaw != 0xffffffffU && alignmentRaw < 16U) {
                alignment = 1U << alignmentRaw;
            }
            if (alignment == 0) alignment = 1;
            IvarLayoutDescriptor ivar;
            ivar.offsetAddress = offsetAddress;
            ivar.alignment = alignment;
            ivar.size = readLittle32(image.bytes(), entryOffset + 28);
            if (const auto offsetField =
                    image.offsetForRuntimeAddress(offsetAddress, sizeof(uint32_t));
                offsetField.has_value()) {
                ivar.offset = readLittle32(image.bytes(), *offsetField);
            }
            const uint64_t nameAddress = readLittle64(image.bytes(), entryOffset + 8);
            if (nameAddress != 0) {
                status = guestString(image, nameAddress, ivar.name,
                                     "Objective-C ivar name");
                if (!status) return status;
            }
            const uint64_t typeAddress = readLittle64(image.bytes(), entryOffset + 16);
            if (typeAddress != 0) {
                status = guestString(image, typeAddress, ivar.type,
                                     "Objective-C ivar type encoding");
                if (!status) return status;
            }
            descriptor.ivarLayout.push_back(std::move(ivar));
        }
    }
    status = parseMethodList(
        image, readLittle64(image.bytes(), classROOffset + kClassROMethodsOffset),
        descriptor.instanceMethods);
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
    status = parseMethodList(
        image,
        readLittle64(image.bytes(), metaClassROOffset + kClassROMethodsOffset),
        descriptor.classMethods);
    if (!status) {
        return status;
    }
    const auto loadMethod = std::find_if(descriptor.classMethods.begin(),
                                         descriptor.classMethods.end(),
                                         [](const auto& method) {
        return std::string_view(selectorName(method.selector)) == "load";
    });
    if (loadMethod != descriptor.classMethods.end()) {
        descriptor.loadImplementation = loadMethod->implementation;
    }
    if (descriptor.name.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Objective-C class has no name");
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
    if (descriptor.protocolList != 0) {
        status = parsePointerList(image, descriptor.protocolList,
                                  descriptor.protocols,
                                  "Objective-C category protocol list");
        if (!status) {
            return status;
        }
    }
    if (descriptor.name.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Objective-C category has no name");
    }
    // A weak-linked category target may remain NULL when the defining
    // framework is absent; dyld ignores such categories. Keep the descriptor
    // parseable so unavailable weak classes do not fail image registration.
    if (descriptor.targetClass == 0) {
        out = std::move(descriptor);
        return core::Status::ok();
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
                if (descriptor.targetClass == 0) {
                    continue;
                }
                out.push_back(std::move(descriptor));
            }
        }
    }
    return core::Status::ok();
}


}  // namespace mosaic::objc::detail
