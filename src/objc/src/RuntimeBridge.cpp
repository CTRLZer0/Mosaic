#include <mosaic/objc/RuntimeBridge.h>

#include <objc/runtime.h>

#include <cstring>
#include <span>

#include <mosaic/core/Log.h>
#include <mosaic/core/Status.h>

namespace mosaic::objc {

namespace {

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
                const auto stringOffset = image.offsetForRuntimeAddress(stringAddress);
                if (!stringOffset.has_value()) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "Objective-C selector name points outside guest memory");
                }
                const auto remaining = image.bytes().subspan(*stringOffset);
                const auto* begin = reinterpret_cast<const char*>(remaining.data());
                if (std::memchr(begin, '\0', remaining.size()) == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "Objective-C selector name is not terminated");
                }
                const SEL selector = sel_registerName(begin);
                writeLittle64(image.mutableBytesForRelocation(), pointerOffset,
                              reinterpret_cast<uint64_t>(selector));
                ++prepared.selectorsRegistered;
            }
        }
    }
    out = prepared;
    return core::Status::ok();
}

}  // namespace mosaic::objc
