#include <mosaic/objc/RuntimeBridge.h>

#include <dlfcn.h>
#include <objc/runtime.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <mosaic/core/Log.h>
#include <mosaic/core/Status.h>

namespace mosaic::objc {

namespace {

constexpr uint32_t kMethodEntrySizeMask = 0x0000fffcU;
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
    out = prepared;
    return core::Status::ok();
}

core::Status registerImage(const loader::MappedImage& image, ObjectiveCImageInfo& info) {
    std::vector<ClassDescriptor> classes;
    auto status = collectClasses(image, classes);
    if (!status || classes.empty()) {
        return status;
    }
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
                return core::Status::error(core::StatusCode::Unsupported,
                                           "Objective-C guest class conflicts with a host class");
            }
            Class guestClass = reinterpret_cast<Class>(descriptor.address);
            if (readClassPair(guestClass, reinterpret_cast<const void*>(objcImageInfo)) !=
                guestClass) {
                return core::Status::error(core::StatusCode::InternalError,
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
            return core::Status::error(core::StatusCode::Unsupported,
                                       "Objective-C guest superclass graph cannot be resolved");
        }
    }
    return core::Status::ok();
}

}  // namespace mosaic::objc
